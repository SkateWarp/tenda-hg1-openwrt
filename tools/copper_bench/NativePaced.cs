using System;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Net.NetworkInformation;
using System.Security.Cryptography;

// Fixed, pre-provisioned copper VLAN benchmark for this isolated test rig.
unsafe class NativeForward {
    const string Lib=@"C:\Windows\System32\Npcap\wpcap.dll";
    static string Nic;
    const int Payload=1452, Seconds=3; static int Batch;
    const uint Lan=0xc0000202, Nat=0xc6336402, Server=0xcb007107, Magic=0x48475350;
    [StructLayout(LayoutKind.Sequential)] struct Filter {public uint len;public IntPtr ptr;}
    [StructLayout(LayoutKind.Sequential)] struct Queue {public uint capacity,length;public IntPtr data;}
    [StructLayout(LayoutKind.Sequential)] struct Stats {public uint recv,drop,ifdrop,capt;}
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate void Callback(IntPtr context,IntPtr hdr,IntPtr data);
    [DllImport("kernel32.dll",CharSet=CharSet.Unicode)] static extern bool SetDllDirectory(string dir);
    [DllImport("kernel32.dll")] static extern uint WaitForSingleObject(IntPtr h,uint ms);
    [DllImport(Lib,CallingConvention=CallingConvention.Cdecl)] static extern IntPtr pcap_open_live(string dev,int snap,int promisc,int ms,StringBuilder err);
    [DllImport(Lib,CallingConvention=CallingConvention.Cdecl)] static extern int pcap_setbuff(IntPtr h,int n);
    [DllImport(Lib,CallingConvention=CallingConvention.Cdecl)] static extern int pcap_setmintocopy(IntPtr h,int n);
    [DllImport(Lib,CallingConvention=CallingConvention.Cdecl)] static extern int pcap_setnonblock(IntPtr h,int v,StringBuilder err);
    [DllImport(Lib,CallingConvention=CallingConvention.Cdecl)] static extern IntPtr pcap_getevent(IntPtr h);
    [DllImport(Lib,CallingConvention=CallingConvention.Cdecl)] static extern IntPtr pcap_geterr(IntPtr h);
    [DllImport(Lib,CallingConvention=CallingConvention.Cdecl)] static extern int pcap_compile(IntPtr h,ref Filter f,string expr,int optimise,uint mask);
    [DllImport(Lib,CallingConvention=CallingConvention.Cdecl)] static extern int pcap_setfilter(IntPtr h,ref Filter f);
    [DllImport(Lib,CallingConvention=CallingConvention.Cdecl)] static extern void pcap_freecode(ref Filter f);
    [DllImport(Lib,CallingConvention=CallingConvention.Cdecl)] static extern int pcap_dispatch(IntPtr h,int count,Callback cb,IntPtr context);
    [DllImport(Lib,CallingConvention=CallingConvention.Cdecl)] static extern uint pcap_sendqueue_transmit(IntPtr h,ref Queue q,int sync);
    [DllImport(Lib,CallingConvention=CallingConvention.Cdecl)] static extern int pcap_stats(IntPtr h,ref Stats s);
    [DllImport(Lib,CallingConvention=CallingConvention.Cdecl)] static extern void pcap_close(IntPtr h);
    static bool down;
    static int sourcePort,sid,total,received,duplicate,invalid,csChecked; static uint nonce;
    static byte[] seen;
    static long lastArrival;
    static IntPtr rx,tx;
    static volatile bool done;
    static string readerError="";
    static readonly ManualResetEvent ready=new ManualResetEvent(false);
    static int U16(byte* p){return (p[0]<<8)|p[1];}
    static uint U32(byte* p){return ((uint)U16(p)<<16)|(uint)U16(p+2);}
    static void Put16(byte* p,int v){p[0]=(byte)(v>>8);p[1]=(byte)v;}
    static void Put32(byte* p,uint v){Put16(p,(int)(v>>16));Put16(p+2,(int)v);}
    static void Mac(byte* b,int side,int end){b[0]=2;b[1]=0x48;b[2]=0x47;b[3]=(byte)side;b[4]=0;b[5]=(byte)end;}
    static uint Sum(byte* b,int bytes){uint acc=0;for(int i=0;i<bytes;i+=2)acc+=(uint)U16(b+i);return acc;}
    static int Check(uint acc){while(acc>65535)acc=(acc&65535)+(acc>>16);return (int)(~acc&65535);}
    static uint Pseudo(byte* ip){return Sum(ip+12,8)+6+20+Payload;}
    static IntPtr Open(){
        var error=new StringBuilder(512);var h=pcap_open_live(Nic,65535,1,2,error);
        if(h==IntPtr.Zero)throw new IOException(error.ToString());
        return h;
    }
    static byte[] MakeTemplate(out uint tcpBase){
        byte[] frame=new byte[(down?26:18)+40+Payload];
        fixed(byte* b=frame){
            Mac(b,down?2:1,down?2:1);Mac(b+6,down?2:1,down?1:2);
            Put16(b+12,0x8100);Put16(b+14,down?3902:3901);Put16(b+16,down?0x8864:0x0800);
            if(down){b[18]=0x11;b[19]=0;Put16(b+20,sid);Put16(b+22,1494);Put16(b+24,0x21);}
            byte* ip=b+(down?26:18);ip[0]=0x45;Put16(ip+2,1492);Put16(ip+4,7);Put16(ip+6,0x4000);ip[8]=64;ip[9]=6;
            Put32(ip+12,down?Server:Lan);Put32(ip+16,down?Nat:Server);Put16(ip+10,Check(Sum(ip,20)));
            byte* tcp=ip+20;Put16(tcp,down?29100:sourcePort);Put16(tcp+2,down?sourcePort:29100);Put32(tcp+8,1);
            tcp[12]=0x50;tcp[13]=0x18;Put16(tcp+14,65535);
            Put32(tcp+20,Magic);Put32(tcp+24,nonce);
            for(int i=12;i<Payload;i++)tcp[20+i]=(byte)(i*17+3);
            tcpBase=Pseudo(ip)+Sum(tcp,20+Payload);
        }
        return frame;
    }
    static void Packet(IntPtr user,IntPtr hdr,IntPtr data){
        byte* b=(byte*)data;int size=Marshal.ReadInt32(hdr,8);
        int off=down?18:26;
        if(size<off+40+Payload||U16(b+12)!=0x8100 || (U16(b+14)&4095)!=(down?3901:3902))return;
        if(down){if(U16(b+16)!=0x0800)return;}else if(U16(b+16)!=0x8864||U16(b+20)!=sid||U16(b+24)!=0x21)return;
        byte* ip=b+off;byte* tcp=ip+20;
        if(ip[0]!=0x45||ip[9]!=6||U32(tcp+20)!=Magic||U32(tcp+24)!=nonce)return;
        uint idx=U32(tcp+28);
        if(idx>=(uint)total||U16(ip+2)!=1492||ip[8]!=63||U32(ip+12)!=(down?Server:Nat)||U32(ip+16)!=(down?Lan:Server)
            ||U16(tcp)!=(down?29100:sourcePort)||U16(tcp+2)!=(down?sourcePort:29100)||U32(tcp+4)!=idx*Payload+1||Check(Sum(ip,20))!=0){invalid++;return;}
        if((idx&255)==0 || idx+1==(uint)total){
            if(Check(Pseudo(ip)+Sum(tcp,20+Payload))!=0){invalid++;return;}csChecked++;
        }
        if(seen[idx]!=0){duplicate++;return;}
        seen[idx]=1;received++;lastArrival=Stopwatch.GetTimestamp();
    }
    static void Read(){
        try{
            IntPtr ev=pcap_getevent(rx);var cb=new Callback(Packet);
            ready.Set();
            while(!done){
                int rc=pcap_dispatch(rx,256,cb,IntPtr.Zero);
                if(rc<0)throw new IOException(Marshal.PtrToStringAnsi(pcap_geterr(rx)));
                if(rc==0 && ev!=IntPtr.Zero)WaitForSingleObject(ev,10);
            }
        }catch(Exception ex){readerError=ex.Message;ready.Set();}
    }
    static bool IsEthernet(NetworkInterface adapter) {
        switch (adapter.NetworkInterfaceType) {
            case NetworkInterfaceType.Ethernet:
            case NetworkInterfaceType.GigabitEthernet:
            case NetworkInterfaceType.FastEthernetT:
            case NetworkInterfaceType.FastEthernetFx:
                return true;
            default:
                return false;
        }
    }

    static int Usage() {
        Console.Error.WriteLine("NativePaced --list");
        Console.Error.WriteLine("NativePaced --preview --nic GUID up|down RATE SID LANE test|unused BATCH");
        Console.Error.WriteLine("NativePaced --send --nic GUID up|down RATE SID LANE UTC_GATE_MS test|unused BATCH");
        return 2;
    }

    static void NumberFrame(byte* tcp, uint baseSum, uint index) {
        uint sequence = index * Payload + 1;
        Put32(tcp + 4, sequence);
        Put32(tcp + 28, index);
        Put16(tcp + 16, Check(baseSum + (sequence >> 16) + (sequence & 65535) +
                                (index >> 16) + (index & 65535)));
    }

    static byte[] Template(bool unused, out uint baseSum) {
        byte[] frame = MakeTemplate(out baseSum);
        if (unused) {
            frame[14] = 0x0f;
            frame[15] = 0x9f;
        }
        return frame;
    }

    static void Preview(Guid adapter, string direction, int rate, int lane, bool unused) {
        uint baseSum;
        byte[] frame = Template(unused, out baseSum);
        // Offline sample vectors use a repeatable nonce. Live trials keep their per-run nonce.
        Console.WriteLine("adapter={0:D} direction={1} rate_mbps={2} seconds={3} frames={4} payload_size={5} batch={6} sid={7} lane={8} vlan={9} nonce={10} transmitted=0",
                          adapter, direction, rate, Seconds, total, Payload, Batch, sid, lane,
                          unused ? 3999 : (down ? 3902 : 3901), nonce);
        int[] indices = { 0, 1, 255, 256, total - 1 };
        using (SHA256 hash = SHA256.Create()) {
            foreach (int index in indices) {
                fixed (byte* bytes = frame) {
                    NumberFrame(bytes + (down ? 26 : 18) + 20, baseSum, (uint)index);
                }
                string digest = BitConverter.ToString(hash.ComputeHash(frame)).Replace("-", "").ToLowerInvariant();
                Console.WriteLine("index={0} bytes={1} sha256={2}", index, frame.Length, digest);
            }
        }
    }

    static int Main(string[] a) {
        CultureInfo.DefaultThreadCurrentCulture = CultureInfo.InvariantCulture;
        if (a.Length == 1 && a[0] == "--list") {
            foreach (NetworkInterface item in NetworkInterface.GetAllNetworkInterfaces()) {
                Guid key;
                if (IsEthernet(item) && Guid.TryParse(item.Id, out key))
                    Console.WriteLine("{0:D}\t{1}\t{2}\t{3}", key, item.OperationalStatus, item.Name, item.Description);
            }
            return 0;
        }
        bool preview = a.Length == 9 && a[0] == "--preview";
        bool send = a.Length == 10 && a[0] == "--send";
        if ((!preview && !send) || a[1] != "--nic")
            return Usage();
        Guid selected;
        int rate, lane;
        long gate = 0;
        int kind = preview ? 7 : 8;
        if (!Guid.TryParse(a[2], out selected) || (a[3] != "up" && a[3] != "down") ||
            !int.TryParse(a[4], out rate) || rate < 50 || rate > 935 ||
            !int.TryParse(a[5], out sid) || sid < 1 || sid > 65535 ||
            !int.TryParse(a[6], out lane) || lane < 0 || lane > 3 ||
            (send && !long.TryParse(a[7], out gate)) ||
            (a[kind] != "unused" && a[kind] != "test") ||
            !int.TryParse(a[kind + 1], out Batch) ||
            !(Batch == 32 || Batch == 128 || Batch == 256 || Batch == 512))
            return Usage();
        NetworkInterface adapter = Array.Find(NetworkInterface.GetAllNetworkInterfaces(), candidate => {
            Guid key;
            return IsEthernet(candidate) && Guid.TryParse(candidate.Id, out key) && key == selected;
        });
        if (adapter == null) {
            Console.Error.WriteLine("The requested Ethernet adapter was not found. Use --list to see the available GUIDs.");
            return 2;
        }
        down = a[3] == "down";
        bool unused = a[kind] == "unused";
        sourcePort = (down ? 42019 : 42018) - 2 * lane;
        nonce = preview ? 0x48473100U + (uint)lane : (uint)(DateTime.UtcNow.Ticks + lane);
        total = (int)((long)rate * 1000000 * Seconds / (8 * Payload));
        if (preview) {
            Preview(selected, a[3], rate, lane, unused);
            return 0;
        }
        long waitMs = gate - (DateTime.UtcNow.Ticks - 621355968000000000L) / 10000L;
        if (adapter.OperationalStatus != OperationalStatus.Up || waitMs < 0 || waitMs > 15000) {
            Console.Error.WriteLine("Select an active Ethernet adapter and a start time within the next 15 seconds.");
            return 2;
        }
        Nic = @"\Device\NPF_" + selected.ToString("B").ToUpperInvariant();
        SetDllDirectory(@"C:\Windows\System32\Npcap");
        seen = new byte[total];
        rx=Open();tx=Open();pcap_setbuff(rx,8*1024*1024);pcap_setmintocopy(rx,1);
        var error=new StringBuilder(512);if(pcap_setnonblock(rx,1,error)!=0)throw new IOException(error.ToString());
        var f=new Filter();
        string filter=down?"ether src 02:48:47:01:00:01 and ether dst 02:48:47:01:00:02":"ether src 02:48:47:02:00:02 and ether dst 02:48:47:02:00:01";
        if(pcap_compile(rx,ref f,filter,1,uint.MaxValue)!=0||pcap_setfilter(rx,ref f)!=0)throw new IOException("capture filter");
        pcap_freecode(ref f);
        uint baseSum;var frame=Template(unused, out baseSum);int n=frame.Length, step=16+n;
        byte[] packed=new byte[Batch*step];
        for(int i=0;i<Batch;i++){
            Buffer.BlockCopy(BitConverter.GetBytes(n),0,packed,i*step+8,4);Buffer.BlockCopy(BitConverter.GetBytes(n),0,packed,i*step+12,4);
            Buffer.BlockCopy(frame,0,packed,i*step+16,n);
        }
        var reader=new Thread(Read);reader.Start();ready.WaitOne();
        int sent=0;double hz=Stopwatch.Frequency;
        long rem=gate-(DateTime.UtcNow.Ticks-621355968000000000L)/10000L;
        if(rem<0||rem>15000)throw new IOException("common start missed");
        long start=Stopwatch.GetTimestamp()+(long)(rem*hz/1000),finish=start;
        try{
            fixed(byte* bytes=packed){
                var q=new Queue{capacity=(uint)packed.Length,data=(IntPtr)bytes};
                while(sent<total && readerError==""){
                    int count=Math.Min(Batch,total-sent);
                    for(int j=0;j<count;j++){
                        byte* tcp=bytes+step*j+16+(down?26:18)+20;
                        NumberFrame(tcp, baseSum, (uint)(sent+j));
                    }
                    long deadline=start+(long)(sent*(double)Payload*8/(rate*1e6)*hz);
                    while(Stopwatch.GetTimestamp()<deadline)Thread.SpinWait(8);
                    q.length=(uint)(step*count);
                    if(pcap_sendqueue_transmit(tx,ref q,0)!=q.length)throw new IOException(Marshal.PtrToStringAnsi(pcap_geterr(tx)));
                    sent+=count;
                }
            }
            finish=Stopwatch.GetTimestamp();Thread.Sleep(600);
        }finally{done=true;reader.Join(2000);}
        var stats=new Stats();pcap_stats(rx,ref stats);pcap_close(rx);pcap_close(tx);
        double elapsed=(Math.Max(lastArrival,finish)-start)/hz;
        Console.WriteLine("{{\"direction\":\"{0}\",\"target_mbps\":{1},\"sent\":{2},\"received_unique\":{3},\"duplicates\":{4},\"invalid\":{5},\"checked_tcp_checksums\":{6},\"payload_size\":{7},\"elapsed_s\":{8:F6},\"offered_mbps\":{9:F3},\"received_mbps\":{10:F3},\"capture_drops\":{11},\"reader_ok\":{12}}}",
          a[3],rate,sent,received,duplicate,invalid,csChecked,Payload,elapsed,sent*Payload*8.0/((finish-start)/hz)/1e6,received*Payload*8.0/elapsed/1e6,stats.drop,readerError==""?"true":"false");
        if(readerError!="")Console.Error.WriteLine(readerError);
        Console.Error.WriteLine("TIMING {0} {1} {2} {3} {4}",start,finish,lastArrival,Stopwatch.Frequency,lane);
        return readerError=="" && sent==total && invalid==0 && (unused||received>0)?0:1;
    }
}
