using System;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Net.NetworkInformation;
using Microsoft.Win32.SafeHandles;

unsafe class SpeedLink {
    const string Lib = @"C:\Windows\System32\Npcap\wpcap.dll";
    static string Device;
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode)] static extern bool SetDllDirectory(string dir);
    [StructLayout(LayoutKind.Sequential)] struct Filter {public uint length; public IntPtr instructions;}
    [StructLayout(LayoutKind.Sequential)] struct SendQueue { public uint capacity, length; public IntPtr data; }
    [StructLayout(LayoutKind.Sequential)] struct Stats {public uint recv,drop,ifdrop,capt;}
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate void Handler(IntPtr ignored, IntPtr hdr, IntPtr data);
    [DllImport(Lib,CallingConvention=CallingConvention.Cdecl)] static extern IntPtr pcap_open_live(string name,int snap,int promisc,int ms,StringBuilder error);
    [DllImport(Lib,CallingConvention=CallingConvention.Cdecl)] static extern int pcap_setmintocopy(IntPtr p, int value);
    [DllImport(Lib,CallingConvention=CallingConvention.Cdecl)] static extern int pcap_setbuff(IntPtr p,int bytes);
    [DllImport(Lib,CallingConvention=CallingConvention.Cdecl)] static extern int pcap_compile(IntPtr p,ref Filter f,string expr,int optimise,uint mask);
    [DllImport(Lib,CallingConvention=CallingConvention.Cdecl)] static extern int pcap_setfilter(IntPtr p, ref Filter f);
    [DllImport(Lib,CallingConvention=CallingConvention.Cdecl)] static extern void pcap_freecode(ref Filter f);
    [DllImport(Lib,CallingConvention=CallingConvention.Cdecl)] static extern int pcap_dispatch(IntPtr p,int count, Handler handler,IntPtr user);
    [DllImport(Lib,CallingConvention=CallingConvention.Cdecl)] static extern void pcap_breakloop(IntPtr p);
    [DllImport(Lib,CallingConvention=CallingConvention.Cdecl)] static extern void pcap_close(IntPtr p);
    [DllImport(Lib,CallingConvention=CallingConvention.Cdecl)] static extern int pcap_stats(IntPtr p,ref Stats stats);
    [DllImport(Lib,CallingConvention=CallingConvention.Cdecl)] static extern uint pcap_sendqueue_transmit(IntPtr p,ref SendQueue queue,int sync);
    static IntPtr rx,tx; static volatile bool done;
    static readonly Stream Stdout=Console.OpenStandardOutput();
    static readonly object WriteLock=new object();
    [DllImport(Lib,CallingConvention=CallingConvention.Cdecl)] static extern IntPtr pcap_geterr(IntPtr p);
    static void Deliver(byte[] bytes,int length){if(length>0){lock(WriteLock){Stdout.Write(bytes,0,length);Stdout.Flush();}}}
    static readonly byte[] output=new byte[256*1024];
    static int used;
    static long injected,delivered,reference,untagged;
    static readonly long[,,] payload=new long[32,2,2];
    static int U16(byte* p){return (p[0]<<8)|p[1];}
    static bool EndMac(byte* p,int side,int end){ return p[0]==2 && p[1]==0x48 && p[2]==0x47 && p[3]==side && p[4]==0 && p[5]==end; }
    static IntPtr Open(){
        var error=new StringBuilder(512);
        var p=pcap_open_live(Device,65535,1,2,error);
        if(p==IntPtr.Zero) throw new IOException(error.ToString());
        return p;
    }
    static void Packet(IntPtr user,IntPtr header,IntPtr data){
        used = FromCapture(data, Marshal.ReadInt32(header, 8), output, used);
    }

    internal static int FromCapture(IntPtr data, int n, byte[] output, int used) {
        if(n<18 || n>2048) return used;
        byte* b=(byte*)data;
        bool tagged=U16(b+12)==0x8100;
        int vlan=tagged?(U16(b+14)&4095):0, offset=tagged?18:14;
        bool client=EndMac(b+6,1,2), ac=EndMac(b+6,2,1);
        int type=U16(b+offset-2);
        {
            if(client || ac) return used;
            if(!tagged) {
                if(EndMac(b,1,2)||EndMac(b+6,1,1)) vlan=3901;
                else if(EndMac(b,2,1)||EndMac(b+6,2,2)) vlan=3902;
                else return used;
                untagged++;
            }
            if(vlan!=3901 && vlan!=3902) return used;
            int ip=offset;
            if(type==0x8864 && n>=ip+8) {
                ip+=6;
                if(b[ip]==0x21) ip++;
                else if(U16(b+ip)==0x21) ip+=2;
                else ip=-1;
            } else if(type!=0x0800) ip=-1;
            if(ip>=0 && n>=ip+40 && b[ip+9]==6){
                int tcp=ip+4*(b[ip]&15);
                if(tcp+20<=n){
                    int sp=U16(b+tcp),dp=U16(b+tcp+2);
                    int port=sp==29100?dp:(dp==29100?sp:0);
                    int bytes=U16(b+ip+2)-(tcp-ip)-(b[tcp+12]>>4)*4;
                    if(port>=42000 && port<42032 && bytes>0)payload[port-42000,vlan-3901,dp==29100?0:1]+=bytes;
                }
            }
        }
        int wire=n+(tagged?0:4);
        output[used++]=(byte)(wire>>8);output[used++]=(byte)wire;
        if(tagged){
            Marshal.Copy(data,output,used,n);output[used+14]=(byte)(vlan>>8);output[used+15]=(byte)vlan;
        }else{
            Marshal.Copy(data,output,used,12);
            output[used+12]=0x81;output[used+13]=0;output[used+14]=(byte)(vlan>>8);output[used+15]=(byte)vlan;
            Marshal.Copy(IntPtr.Add(data,12),output,used+16,n-12);
        }
        delivered++;
        return used + wire;
    }
    internal static void FromPipe(Stream input, byte[] queuebuf, Action<byte[], int> loopback, Action<int> submit) {
        byte[] inbuf=new byte[196608], refbuf=new byte[196608];
        int pending=0;
        while(!done){
            int nr=input.Read(inbuf,pending,65536);
            if (nr == 0) {
                if (pending != 0)
                    throw new EndOfStreamException("Incomplete WSL relay frame");
                break;
            }
            pending+=nr;int pos=0,qi=0,ri=0;
            while(pending-pos>=2){
                int n=(inbuf[pos]<<8)|inbuf[pos+1];
                if(n<18 || n>2048)throw new InvalidDataException("frame length");
                if(pending-pos<n+2)break;
                int start=pos+2;pos+=n+2;
                fixed(byte* b=&inbuf[start]){
                    int vlan=U16(b+14)&4095;
                    if(U16(b+12)!=0x8100 || !((vlan==3901 && EndMac(b+6,1,2)) || (vlan==3902 && EndMac(b+6,2,1)))) continue;
                    bool refpair=(EndMac(b+6,1,2)&&EndMac(b,2,1)) || (EndMac(b+6,2,1)&&EndMac(b,1,2));
                    if(refpair && n>=38 && U16(b+16)==0x0800 && b[30]==198&&b[31]==18&&b[34]==198&&b[35]==18){
                        int tag=vlan==3901?3902:3901;
                        Buffer.BlockCopy(inbuf,start-2,refbuf,ri,n+2);refbuf[ri+16]=(byte)(tag>>8);refbuf[ri+17]=(byte)tag;
                        ri+=n+2;reference++;continue;
                    }
                }
                fixed(byte* h=&queuebuf[qi]){
                    ((uint*)h)[0]=0;((uint*)h)[1]=0;((uint*)h)[2]=(uint)n;((uint*)h)[3]=(uint)n;
                }
                Buffer.BlockCopy(inbuf,start,queuebuf,qi+16,n);qi+=16+n;injected++;
            }
            if (ri>0) loopback(refbuf,ri);
            if (qi>0) submit(qi);
            if(pos>0){pending-=pos;if(pending>0)Buffer.BlockCopy(inbuf,pos,inbuf,0,pending);}
        }
    }

    [DllImport("kernel32.dll")] static extern uint GetCurrentThreadId();
    [DllImport("kernel32.dll", SetLastError=true)] static extern SafeWaitHandle OpenThread(uint access, bool inherit, uint id);
    [DllImport("kernel32.dll", SetLastError=true)] static extern bool CancelSynchronousIo(SafeWaitHandle thread);
    internal static uint inputThreadId;

    internal static void RecordInputThread() {
        Volatile.Write(ref inputThreadId, GetCurrentThreadId());
    }

    internal static bool JoinInput(Thread thread) {
        // A failed capture can leave the peer pipe open. Cancel only this worker's blocking I/O.
        var timer = Stopwatch.StartNew();
        while (!thread.Join(75)) {
            uint id = Volatile.Read(ref inputThreadId);
            if (id != 0) {
                using (var handle = OpenThread(1, false, id)) {
                    if (!handle.IsInvalid)
                        CancelSynchronousIo(handle);
                }
            }
            if (timer.ElapsedMilliseconds > 5000)
                return false;
        }
        return true;
    }

    internal static FileStream CreateReadyFile(string path) {
        var ready = new FileStream(path, FileMode.CreateNew, FileAccess.Write, FileShare.Read | FileShare.Delete,
                                   4096, FileOptions.DeleteOnClose);
        try {
            var data = Encoding.ASCII.GetBytes("ready");
            ready.Write(data, 0, data.Length);
            ready.Flush();
            return ready;
        } catch {
            ready.Dispose();
            throw;
        }
    }

    static void Transmit() {
        RecordInputThread();
        try {
            using (var input = Console.OpenStandardInput()) {
                byte[] queue = new byte[2 * 196608];
                var pin = GCHandle.Alloc(queue, GCHandleType.Pinned);
                try {
                    var send = new SendQueue { capacity=(uint)queue.Length, data=pin.AddrOfPinnedObject() };
                    FromPipe(input, queue, Deliver, count => {
                        send.length = (uint)count;
                        if (pcap_sendqueue_transmit(tx, ref send, 0) != send.length)
                            throw new IOException("Npcap send queue");
                    });
                } finally {
                    pin.Free();
                }
            }
        } catch (Exception e) {
            if (!done) {
                Console.Error.WriteLine(e.Message);
                Environment.ExitCode = 1;
            }
        } finally {
            done = true;
            pcap_breakloop(rx);
        }
    }

    static int Usage() {
        Console.Error.WriteLine("SpeedLink --list");
        Console.Error.WriteLine("SpeedLink --preview --nic GUID");
        Console.Error.WriteLine("SpeedLink --relay --nic GUID --ready PATH");
        return 2;
    }

    static int Main(string[] args) {
        if (args.Length == 1 && args[0] == "--list")
            return BenchAdapter.List();
        bool preview = args.Length == 3 && args[0] == "--preview";
        bool live = args.Length == 5 && args[0] == "--relay" && args[3] == "--ready";
        Guid selected;
        if ((!preview && !live) || args[1] != "--nic" || !Guid.TryParse(args[2], out selected))
            return Usage();
        var adapter = BenchAdapter.Find(selected);
        if (adapter == null) {
            Console.Error.WriteLine("The requested Ethernet adapter was not found. Use --list to see the available GUIDs.");
            return 2;
        }
        if (preview) {
            Console.WriteLine("adapter={0:D} lan_vlan=3901 pppoe_vlan=3902 binary_stdio=true transmitted=0", selected);
            return 0;
        }
        if (adapter.OperationalStatus != OperationalStatus.Up || !Console.IsInputRedirected || !Console.IsOutputRedirected) {
            Console.Error.WriteLine("The relay requires an active Ethernet adapter and redirected binary input and output.");
            return 2;
        }
        string ready;
        try {
            ready = Path.GetFullPath(args[4]);
        } catch (Exception e) {
            Console.Error.WriteLine(e.Message);
            return 2;
        }
        if (!Directory.Exists(Path.GetDirectoryName(ready)) || File.Exists(ready)) {
            Console.Error.WriteLine("Select a fresh readiness file in an existing job directory.");
            return 2;
        }

        Device = BenchAdapter.DeviceName(selected);
        SetDllDirectory(@"C:\Windows\System32\Npcap");
        Thread worker = null;
        FileStream marker = null;
        try {
            rx = Open();
            tx = Open();
            pcap_setbuff(rx, 8 * 1024 * 1024);
            pcap_setmintocopy(rx, 1);
            const string filter = "ether dst 02:48:47:01:00:02 or ether dst 02:48:47:02:00:01 or ether src 02:48:47:01:00:01 or ether src 02:48:47:02:00:02";
            var compiled = new Filter();
            if (pcap_compile(rx, ref compiled, filter, 1, uint.MaxValue) != 0)
                throw new IOException("capture filter compilation failed");
            try {
                if (pcap_setfilter(rx, ref compiled) != 0)
                    throw new IOException("capture filter installation failed");
            } finally {
                pcap_freecode(ref compiled);
            }
            marker = CreateReadyFile(ready);
            var sender = new Thread(Transmit);
            sender.IsBackground = true;
            sender.Start();
            worker = sender;
            var cb = new Handler(Packet);
            while (!done) {
                used = 0;
                int rc = pcap_dispatch(rx, 96, cb, IntPtr.Zero);
                if (rc < 0 && !done)
                    throw new IOException("capture dispatch " + rc + " " + Marshal.PtrToStringAnsi(pcap_geterr(rx)));
                Deliver(output, used);
            }
        } catch (Exception e) {
            Console.Error.WriteLine(e.Message);
            Environment.ExitCode = 1;
        } finally {
            done = true;
            if (marker != null)
                marker.Dispose();
            if (worker != null && !JoinInput(worker)) {
                Console.Error.WriteLine("The Windows input worker did not stop. Closing this relay process.");
                Environment.Exit(1); // Windows closes the process-owned capture handles without racing the worker.
            }
            if (rx != IntPtr.Zero) {
                var stats = new Stats();
                pcap_stats(rx, ref stats);
                Console.Error.WriteLine("pcap_received={0} pcap_dropped={1} pcap_ifdrop={2} sent={3} delivered={4} reference={5} untagged={6}", stats.recv, stats.drop, stats.ifdrop, injected, delivered, reference, untagged);
                for (int i=0; i<32; i++)
                    if (payload[i,1,0] + payload[i,0,1] > 0)
                        Console.Error.WriteLine("port={0} ppp_up_payload={1} lan_down_payload={2}", 42000+i, payload[i,1,0], payload[i,0,1]);
                pcap_close(rx);
            }
            if (tx != IntPtr.Zero)
                pcap_close(tx);
        }
        return Environment.ExitCode;
    }
}
