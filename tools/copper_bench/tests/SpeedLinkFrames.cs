using System;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Threading;

internal static unsafe class SpeedLinkFrames {
    static int checks;
    static readonly byte[] Client = {2, 0x48, 0x47, 1, 0, 2};
    static readonly byte[] Lan = {2, 0x48, 0x47, 1, 0, 1};
    static readonly byte[] Ac = {2, 0x48, 0x47, 2, 0, 1};
    static readonly byte[] Wan = {2, 0x48, 0x47, 2, 0, 2};
    static readonly byte[] Other = {2, 1, 2, 3, 4, 5};

    static void Check(bool ok, string what) {
        if (!ok) throw new Exception(what);
        checks++;
    }

    static void Put(byte[] b, int p, int v) {
        b[p] = (byte)(v >> 8);
        b[p+1] = (byte)v;
    }

    static byte[] Frame(byte[] src, byte[] dst, int vlan, int type, int length) {
        byte[] b = new byte[length];
        for (int i = 0; i < b.Length; i++) b[i] = (byte)(3 + 7*i);
        dst.CopyTo(b, 0);
        src.CopyTo(b, 6);
        Put(b, 12, 0x8100);
        Put(b, 14, vlan);
        Put(b, 16, type);
        return b;
    }

    static byte[] Strip(byte[] b) {
        return b.Take(12).Concat(b.Skip(16)).ToArray();
    }

    static byte[] Retag(byte[] b, int tag) {
        byte[] result = (byte[])b.Clone();
        Put(result, 14, tag);
        return result;
    }

    static byte[] PipeRecord(byte[] b) {
        return new byte[] { (byte)(b.Length >> 8), (byte)b.Length }.Concat(b).ToArray();
    }

    // Windows pcap_pkthdr has two zero timestamp words and two little-endian lengths.
    static byte[] QueueRecord(byte[] frame) {
        byte[] header = new byte[16];
        for (int i = 0; i < 2; i++) {
            header[8+4*i] = (byte)frame.Length;
            header[9+4*i] = (byte)(frame.Length >> 8);
        }
        return header.Concat(frame).ToArray();
    }

    static void Capture() {
        byte[] lan = Frame(Lan, Client, 3901, 0x0800, 292);
        byte[] wan = Frame(Wan, Ac, 3902, 0x8864, 1518);
        var inputs = new byte[][] {
            Retag(lan, 0xb000 | 3901), wan, Strip(lan), Strip(wan),
            Frame(Client, Lan, 3901, 0x0800, 256), Frame(Ac, Wan, 3902, 0x8863, 60),
            Retag(lan, 200), Strip(Frame(Other, Other, 3901, 0x0806, 60)), new byte[17], new byte[2049]
        };
        int used = 0;
        byte[] actual = new byte[8192];
        foreach (byte[] frame in inputs) {
            fixed (byte* data = frame) used = SpeedLink.FromCapture((IntPtr)data, frame.Length, actual, used);
        }
        var expected = new [] { lan, wan, lan, wan }.SelectMany(PipeRecord);
        Check(actual.Take(used).SequenceEqual(expected), "NIC to WSL framing, normalization and admission");
    }

    sealed class SplitReads : MemoryStream {
        readonly int[] chunks = {1, 1, 14, 2, 1024, 5, 65536};
        int cursor;
        public SplitReads(byte[] b) : base(b) {}
        public override int Read(byte[] b, int off, int count) {
            int n = chunks[Math.Min(cursor++, chunks.Length-1)];
            return base.Read(b, off, Math.Min(count, n));
        }
    }

    static void Pipe() {
        byte[] lan = Frame(Client, Lan, 3901, 0x0800, 1518);
        byte[] wan = Frame(Ac, Wan, 3902, 0x8864, 2048);
        byte[] disc = Frame(Ac, Wan, 3902, 0x8863, 18);
        byte[] refUp = Frame(Client, Ac, 3901, 0x0800, 60);
        byte[] refDown = Frame(Ac, Client, 3902, 0x0800, 128);
        foreach (var b in new [] {refUp, refDown}) {
            b[30]=198; b[31]=18; b[34]=198; b[35]=18;
        }
        byte[][] inputs = { lan, wan, disc, refUp, refDown, Strip(lan), Retag(lan, 5),
                            Retag(lan, 3902), Frame(Other, Wan, 3902, 0x8864, 1518) };
        byte[] queue = new byte[393216];
        using (var actual = new MemoryStream())
        using (var back = new MemoryStream())
        using (var pipe = new SplitReads(inputs.SelectMany(PipeRecord).ToArray())) {
            SpeedLink.FromPipe(pipe, queue, (b,n) => back.Write(b,0,n), n => actual.Write(queue,0,n));
            Check(actual.ToArray().SequenceEqual(new [] {lan, wan, disc}.SelectMany(QueueRecord)),
                  "WSL to NIC bytes and queue headers");
            Check(back.ToArray().SequenceEqual(new [] {Retag(refUp,3902),Retag(refDown,3901)}.SelectMany(PipeRecord)),
                  "reference traffic returns to WSL on the opposite VLAN");
        }
        byte[][] bad = {new byte[] {0}, new byte[] {0, 20, 1, 2}, new byte[] {0,17},new byte[] {8,1}};
        foreach (byte[] frame in bad) {
            bool rejected = false;
            using (var pipe = new SplitReads(frame)) {
                try {
                    SpeedLink.FromPipe(pipe,queue,(b,n) => {throw new Exception("unexpected loopback");},
                                       n => {throw new Exception("unexpected submission");});
                } catch(InvalidDataException) { rejected = true; }
                  catch(EndOfStreamException) { rejected = true; }
            }
            Check(rejected, "invalid or interrupted pipe record");
        }
    }

    static void Markers() {
        string file = Path.Combine(Path.GetTempPath(), Guid.NewGuid().ToString("N") + ".ready");
        using (var marker = SpeedLink.CreateReadyFile(file)) {
            using (var input = new FileStream(file, FileMode.Open, FileAccess.Read, FileShare.ReadWrite|FileShare.Delete))
            using (var reader = new StreamReader(input))
                Check(reader.ReadToEnd() == "ready", "job readiness content");
            bool collision = false;
            try { using (var second = SpeedLink.CreateReadyFile(file)) {} }
            catch (IOException) { collision = true; }
            catch (UnauthorizedAccessException) { collision = true; }
            Check(collision, "second job cannot claim the same readiness path");
        }
        Check(!File.Exists(file), "job readiness file removed");
        File.WriteAllText(file, "prior");
        try {
            bool collision = false;
            try {using (var second = SpeedLink.CreateReadyFile(file)) {}}
            catch (IOException) {collision = true;}
            Check(collision && File.ReadAllText(file) == "prior", "prior marker is preserved");
        } finally {File.Delete(file);}
    }

    static void CancelInput() {
        using (var started = new ManualResetEvent(false)) {
            bool cancelled = false;
            var worker = new Thread(() => {
                SpeedLink.RecordInputThread();
                using (var pipe = Console.OpenStandardInput()) {
                    started.Set();
                    try { cancelled = pipe.ReadByte() < 0; }
                    catch(IOException) { cancelled = true; }
                    catch(OperationCanceledException) { cancelled = true; }
                }
            });
            worker.IsBackground = true;
            worker.Start();
            Check(started.WaitOne(2000), "input worker started");
            Check(SpeedLink.JoinInput(worker) && cancelled, "blocked input worker cancelled while parent still owns its writer");
        }
    }

    static void NoCaptureLibraries() {
        foreach (ProcessModule dll in Process.GetCurrentProcess().Modules) {
            string name = dll.ModuleName.ToLowerInvariant();
            if (name == "wpcap.dll" || name == "packet.dll") throw new Exception("capture library loaded");
        }
        checks++;
    }

    static int Main(string[] args) {
        NoCaptureLibraries();
        if (args.Length == 1 && args[0] == "blocked-input")
            CancelInput();
        else if (args.Length == 0) {
            Capture();
            Pipe();
            Markers();
        } else return 2;
        NoCaptureLibraries();
        Console.WriteLine("{0} checks passed; no capture libraries loaded", checks);
        return 0;
    }
}
