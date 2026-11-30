using System;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

// Measure an existing UDP identity entry over the isolated HG1 copper fixture.
unsafe class HalfBridgeWireRate {
    const string Lib=@"C:\Windows\System32\Npcap\wpcap.dll";
    static string adapter;
    const int Payload = 1464;
    const int Seconds = 3;
    const int Batch = 256;
    const int ClientPort = 42000;
    const int ServerPort = 29100;
    const int Ipv4Length = 1492;
    const int UdpLength = 8 + Payload;
    const uint Client = 0xc6336402;
    const uint Server = 0xcb007107;
    const uint Magic = 0x48475350;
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
    static int sid,total,received,duplicate,invalid,csChecked; static uint nonce;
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
    static uint Pseudo(byte* ip) { return Sum(ip + 12, 8) + 17 + UdpLength; }
    static IntPtr Open(){
        var error=new StringBuilder(512);var h=pcap_open_live(adapter,65535,1,2,error);
        if(h==IntPtr.Zero)throw new IOException(error.ToString());
        return h;
    }
    static byte[] MakeTemplate(out uint udpBase)
    {
        int ipOffset = down ? 26 : 18;
        byte[] frame = new byte[ipOffset + Ipv4Length];
        fixed (byte* ethernet = frame)
        {
            Mac(ethernet, down ? 2 : 1, down ? 2 : 1);
            Mac(ethernet + 6, down ? 2 : 1, down ? 1 : 2);
            Put16(ethernet + 12, 0x8100);
            Put16(ethernet + 14, down ? 3902 : 3901);
            Put16(ethernet + 16, down ? 0x8864 : 0x0800);
            if (down)
            {
                ethernet[18] = 0x11;
                Put16(ethernet + 20, sid);
                Put16(ethernet + 22, Ipv4Length + 2);
                Put16(ethernet + 24, 0x21);
            }

            byte* ip = ethernet + ipOffset;
            ip[0] = 0x45;
            Put16(ip + 2, Ipv4Length);
            Put16(ip + 4, 7);
            Put16(ip + 6, 0x4000);
            ip[8] = 64;
            ip[9] = 17;
            Put32(ip + 12, down ? Server : Client);
            Put32(ip + 16, down ? Client : Server);
            Put16(ip + 10, Check(Sum(ip, 20)));

            byte* udp = ip + 20;
            Put16(udp, down ? ServerPort : ClientPort);
            Put16(udp + 2, down ? ClientPort : ServerPort);
            Put16(udp + 4, UdpLength);
            byte* payload = udp + 8;
            Put32(payload, Magic);
            Put32(payload + 4, nonce);
            for (int i = 12; i < Payload; i++)
                payload[i] = (byte)(i * 17 + 3);
            udpBase = Pseudo(ip) + Sum(udp, UdpLength);
        }

        return frame;
    }

    static void Packet(IntPtr user, IntPtr header, IntPtr data)
    {
        byte* frame = (byte*)data;
        int length = Marshal.ReadInt32(header, 8);
        int ipOffset = down ? 18 : 26;
        if (length < ipOffset + Ipv4Length || U16(frame + 12) != 0x8100 ||
            (U16(frame + 14) & 4095) != (down ? 3901 : 3902))
            return;
        if (down)
        {
            if (U16(frame + 16) != 0x0800)
                return;
        }
        else if (U16(frame + 16) != 0x8864 || frame[18] != 0x11 || frame[19] != 0 ||
                 U16(frame + 20) != sid || U16(frame + 22) != Ipv4Length + 2 ||
                 U16(frame + 24) != 0x21)
        {
            return;
        }

        byte* ip = frame + ipOffset;
        byte* udp = ip + 20;
        byte* payload = udp + 8;
        if (ip[0] != 0x45 || ip[9] != 17 || U32(payload) != Magic || U32(payload + 4) != nonce)
            return;

        uint sequence = U32(payload + 8);
        if (sequence >= (uint)total || U16(ip + 2) != Ipv4Length || ip[8] != 63 ||
            U32(ip + 12) != (down ? Server : Client) || U32(ip + 16) != (down ? Client : Server) ||
            U16(udp) != (down ? ServerPort : ClientPort) ||
            U16(udp + 2) != (down ? ClientPort : ServerPort) ||
            U16(udp + 4) != UdpLength || U16(udp + 6) == 0 || Check(Sum(ip, 20)) != 0)
        {
            invalid++;
            return;
        }
        if ((sequence & 255) == 0 || sequence + 1 == (uint)total)
        {
            if (Check(Pseudo(ip) + Sum(udp, UdpLength)) != 0)
            {
                invalid++;
                return;
            }
            csChecked++;
        }
        if (seen[sequence] != 0)
        {
            duplicate++;
            return;
        }

        seen[sequence] = 1;
        received++;
        lastArrival = Stopwatch.GetTimestamp();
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
    static int Main(string[] a){
        CultureInfo.DefaultThreadCurrentCulture=CultureInfo.InvariantCulture;
        SetDllDirectory(@"C:\Windows\System32\Npcap");
        Guid adapterId;
        int rate;
        if (a.Length != 4 || (a[0] != "up" && a[0] != "down") ||
            !int.TryParse(a[1], out rate) || rate < 50 || rate > 935 ||
            !Guid.TryParse(a[2], out adapterId) || (a[3] != "active" && a[3] != "retired"))
            return 2;

        down = a[0] == "down";
        adapter = @"\Device\NPF_" + adapterId.ToString("B").ToUpperInvariant();
        sid = 0x2345;
        bool retired = a[3] == "retired";
        nonce = (uint)DateTime.UtcNow.Ticks;
        total=(int)((long)rate*1000000*Seconds/(8*Payload));seen=new byte[total];
        rx=Open();tx=Open();pcap_setbuff(rx,8*1024*1024);pcap_setmintocopy(rx,1);
        var error=new StringBuilder(512);if(pcap_setnonblock(rx,1,error)!=0)throw new IOException(error.ToString());
        var f=new Filter();
        string filter=down?"ether src 02:48:47:01:00:01 and ether dst 02:48:47:01:00:02":"ether src 02:48:47:02:00:02 and ether dst 02:48:47:02:00:01";
        if(pcap_compile(rx,ref f,filter,1,uint.MaxValue)!=0||pcap_setfilter(rx,ref f)!=0)throw new IOException("capture filter");
        pcap_freecode(ref f);
        uint baseSum;
        var frame = MakeTemplate(out baseSum);
        int n = frame.Length, step = 16 + n;
        byte[] packed=new byte[Batch*step];
        for(int i=0;i<Batch;i++){
            Buffer.BlockCopy(BitConverter.GetBytes(n),0,packed,i*step+8,4);Buffer.BlockCopy(BitConverter.GetBytes(n),0,packed,i*step+12,4);
            Buffer.BlockCopy(frame,0,packed,i*step+16,n);
        }
        var reader=new Thread(Read);reader.Start();ready.WaitOne();
        int sent=0;double hz=Stopwatch.Frequency;
        long start = Stopwatch.GetTimestamp(), finish = start;
        try{
            fixed(byte* bytes=packed){
                var q=new Queue{capacity=(uint)packed.Length,data=(IntPtr)bytes};
                while(sent<total && readerError==""){
                    int count=Math.Min(Batch,total-sent);
                    for(int j=0;j<count;j++){
                        uint sequence = (uint)(sent + j);
                        byte* udp = bytes + step * j + 16 + (down ? 26 : 18) + 20;
                        Put32(udp + 16, sequence);
                        int checksum = Check(baseSum + (sequence >> 16) + (sequence & 65535));
                        Put16(udp + 6, checksum == 0 ? 65535 : checksum);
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
        Console.WriteLine("{{\"direction\":\"{0}\",\"target_mbps\":{1},\"sent\":{2},\"received_unique\":{3},\"duplicates\":{4},\"invalid\":{5},\"checked_udp_checksums\":{6},\"payload_size\":{7},\"elapsed_s\":{8:F6},\"offered_mbps\":{9:F3},\"received_mbps\":{10:F3},\"capture_drops\":{11},\"reader_ok\":{12}}}",
          a[0],rate,sent,received,duplicate,invalid,csChecked,Payload,elapsed,sent*Payload*8.0/((finish-start)/hz)/1e6,received*Payload*8.0/elapsed/1e6,stats.drop,readerError==""?"true":"false");
        if(readerError!="")Console.Error.WriteLine(readerError);
        bool expectedForwarding = retired ? received == 0 : received > 0;
        return readerError == "" && sent == total && invalid == 0 && expectedForwarding ? 0 : 1;
    }
}
