#!/usr/bin/env python3
"""Isolated Linux PPPoE/NAT and byte-exact VLAN bridge lab. No HG1 access."""
import glob
import json
import os
from pathlib import Path
import socket
import struct
import subprocess as sp
import sys
import tempfile
import time

SELF = str(Path(__file__).resolve())

def run(*args, **kw):
    p=sp.run(args, text=True, stdout=sp.PIPE, stderr=sp.PIPE, **kw)
    if p.returncode:
        raise RuntimeError(str(args)+': '+p.stdout+p.stderr)
    return p.stdout

def frames():
    out = []
    dst = bytes.fromhex('020000000002')
    src = bytes.fromhex('020000000001')
    for vid in range(1, 4095):
        tci = vid | ((vid % 8) << 13) | ((vid % 2) << 12)
        out.append(dst+src+struct.pack('!HHH',0x8100,tci,0x88b5)+b'HG1LAB'+struct.pack('!I',vid)+bytes(72))
    for tci in (0, 0x1000, 0xe000, 0xf000):
        out.append(dst+src+struct.pack('!HHH',0x8100,tci,0x88b5)+b'HG1LAB'+bytes(76))
    for outer in (0x88a8, 0x8100):
        for vid in (1,20,4025,4094):
            out.append(dst+src+struct.pack('!HHHHH',outer,0xf000|vid,0x8100,0xb014,0x88b5)+b'HG1LAB'+bytes(72))
    out.append(dst+src+struct.pack('!H',0x88b5)+b'HG1LAB'+bytes(80))
    return out

def packet_receiver(iface, report):
    s = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(3))
    s.setsockopt(263, 8, 1)  # PACKET_AUXDATA: reconstruct tags stripped by Linux RX
    s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4*1024*1024)
    s.bind((iface, 0)); s.settimeout(1)
    expected = {frame.hex() for frame in frames()}; received = set(); foreign = 0
    Path(report+'.ready').touch()
    end = time.monotonic()+20
    while time.monotonic() < end and received != expected:
        try: data, ancillary, flags, addr = s.recvmsg(65535,128)
        except socket.timeout: continue
        if b'HG1LAB' not in data: continue
        for level, kind, buf in ancillary:
            if level == 263 and kind == 8 and len(buf) >= 20:
                status, length, snaplen, mac, net, tci, tpid = struct.unpack('IIIHHHH',buf[:20])
                if status & (1 << 4):
                    data = data[:12]+struct.pack('!HH',tpid if status & (1 << 6) else 0x8100,tci)+data[12:]
        value = data.hex()
        if value not in expected: foreign += 1
        received.add(value)
    Path(report).write_text(json.dumps({'expected':len(expected),'received':len(received),
                                       'missing':len(expected-received),'modified':foreign,
                                       'missing_example_hex':sorted(expected-received)[:16]}))
    assert received == expected and foreign == 0

def packet_sender(iface):
    s=socket.socket(socket.AF_PACKET,socket.SOCK_RAW);s.bind((iface,0))
    for i,frame in enumerate(frames()):
        s.send(frame)
        if i % 16 == 0: time.sleep(.002)

def lab():
    if os.geteuid() != 0: raise SystemExit('Run as root; this test creates private namespaces.')
    if len(sys.argv) == 1:
        os.execvp('unshare',['unshare','--mount','--net','--pid','--fork','--kill-child=TERM',
                            '--mount-proc','--propagation','private',sys.executable,SELF,
                            '--isolated',os.readlink('/proc/self/ns/net'),os.readlink('/proc/self/ns/mnt')])
    assert len(sys.argv)==4 and sys.argv[1]=='--isolated' and os.getpid()==1
    assert os.readlink('/proc/self/ns/net')!=sys.argv[2] and os.readlink('/proc/self/ns/mnt')!=sys.argv[3]
    run('mount','-t','tmpfs','-o','size=4m','tmpfs','/run')
    run('mount','-t','tmpfs','-o','size=4m','tmpfs','/etc/ppp')
    children=[]; report={'scope':'isolated host Linux networking; not HG1 ASIC or target firmware',
                         'kernel':os.uname().release,'checks':[]}
    def check(name, value):
        report['checks'].append({'name':name,'pass':bool(value)})
        assert value, name
    with tempfile.TemporaryDirectory(prefix='hg1-network-lab-') as directory:
        tmp=Path(directory)
        def spawn(args, log):
            p=sp.Popen(args,stdout=open(tmp/log,'w'),stderr=sp.STDOUT);children.append(p);return p
        def wait_for(predicate, seconds=12):
            deadline=time.monotonic()+seconds
            while time.monotonic()<deadline:
                if predicate():return
                time.sleep(.1)
            raise RuntimeError('Timed out waiting for lab state')
        try:
            ac=spawn(['unshare','--net','sleep','180'],'ac-ns.log')
            client=spawn(['unshare','--net','sleep','180'],'client-ns.log')
            for p in (ac,client):
                wait_for(lambda:os.readlink('/proc/%d/ns/net'%p.pid)!=os.readlink('/proc/self/ns/net'))
            def ns(p,*args):return run('nsenter','-t',str(p.pid),'-n','--',*args)
            def nsargs(p,*args):return ['nsenter','-t',str(p.pid),'-n','--']+list(args)
            run('ip','link','add','gpon0','type','veth','peer','name','ac0')
            run('ip','link','add','eth0','type','veth','peer','name','client0')
            run('ip','link','set','ac0','netns',str(ac.pid))
            run('ip','link','set','client0','netns',str(client.pid))
            for iface in ('lo','eth0','gpon0'):run('ip','link','set',iface,'up')
            for p,iface in ((ac,'ac0'),(client,'client0')):
                ns(p,'ip','link','set',iface,'up');ns(p,'ip','link','set','lo','up')
            run('ip','addr','add','192.0.2.1/24','dev','eth0')
            ns(ac,'ip','addr','add','203.0.113.8/32','dev','lo')
            Path('/proc/sys/net/ipv4/ip_forward').write_text('1\n')
            for field in ('all','default'):
                Path('/proc/sys/net/ipv4/conf/'+field+'/rp_filter').write_text('0\n')
            # Real PPPoE discovery/session over service VLAN 20.
            run('ip','link','add','link','gpon0','name','gpon0.20','type','vlan','id','20')
            run('ip','link','set','gpon0.20','up')
            ns(ac,'ip','link','add','link','ac0','name','ac0.20','type','vlan','id','20')
            ns(ac,'ip','link','set','ac0.20','up')
            opts=tmp/'ac-options'
            opts.write_text('noauth\nnobsdcomp\nnodeflate\nnovj\nip-up-script /bin/true\nip-down-script /bin/true\n')
            plugin=next(Path('/usr/lib/pppd').glob('*/rp-pppoe.so'))
            def connect(ip):
                ns(ac,'pppoe-server','-I','ac0.20','-L','198.51.100.1','-R',ip,'-k','-N','1',
                   '-X',str(tmp/'ac.pid'),'-O',str(opts),'-q','/usr/sbin/pppd','-Q','/usr/sbin/pppoe')
                p=spawn(['pppd','plugin',str(plugin),'gpon0.20','noauth','noipdefault',
                         'ipcp-accept-local','ipcp-accept-remote','defaultroute','nodetach',
                         'noaccomp','nopcomp','novj','nobsdcomp','nodeflate','mtu','1492','mru','1492',
                         'ip-up-script','/bin/true','ip-down-script','/bin/true'],'ppp-'+ip+'.log')
                wait_for(lambda:ip in run('ip','-o','-4','addr'))
                check('PPPoE session on VLAN 20, address '+ip,ip in run('ip','-o','-4','addr'))
                return p
            ppp=connect('198.51.100.42')
            nft='''table inet lab {
chain forward { type filter hook forward priority 0; policy drop;
ct state established,related accept
iifname "eth0" oifname "ppp0" accept
}
chain nat { type nat hook postrouting priority 100; policy accept; oifname "ppp0" masquerade; }
}'''
            run('nft','-f','-',input=nft)
            dns=spawn(['dnsmasq','--no-daemon','--conf-file=/dev/null','--port=0','--interface=eth0',
                       '--bind-interfaces','--dhcp-range=192.0.2.100,192.0.2.100,255.255.255.0,1h',
                       '--dhcp-option=3,192.0.2.1','--dhcp-leasefile='+str(tmp/'leases')],'dhcp.log')
            hook=tmp/'lease.sh'
            hook.write_text('#!/bin/sh\n[ "$1" = bound ] || exit 0\nprintf "%s %s %s\\n" "$ip" "$subnet" "$router" > '+str(tmp/'lease')+'\n')
            hook.chmod(0o700)
            ns(client,'timeout','12','busybox','udhcpc','-i','client0','-s',str(hook),'-n','-q','-t','4')
            check('LAN obtains private DHCP lease and default gateway',
                  (tmp/'lease').read_text().strip()=='192.0.2.100 255.255.255.0 192.0.2.1')
            ns(client,'ip','addr','add','192.0.2.100/24','dev','client0')
            ns(client,'ip','route','add','default','via','192.0.2.1')
            check('LAN ICMP routes through PPPoE', '0% packet loss' in ns(client,'ping','-c','2','-W','2','203.0.113.8'))
            check('1492-byte IP packet crosses PPPoE', '0% packet loss' in ns(client,'ping','-c','1','-W','2','-M','do','-s','1464','203.0.113.8'))
            server='''import socket
s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM);s.bind(('203.0.113.8',9999))
while True:
 data,peer=s.recvfrom(4096);s.sendto(peer[0].encode()+b':'+data,peer)
'''
            spawn(nsargs(ac,sys.executable,'-u','-c',server),'udp.log')
            probe="import socket;s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM);s.settimeout(4);s.sendto(b'hg1',('203.0.113.8',9999));print(s.recv(4096).decode())"
            wait_for(lambda:(tmp/'udp.log').exists());time.sleep(.2)
            check('UDP reply proves NAT source is PPP address',ns(client,sys.executable,'-c',probe).strip()=='198.51.100.42:hg1')
            tcp_server='''import socket
s=socket.socket();s.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1);s.bind(('203.0.113.8',9998));s.listen(1)
c,peer=s.accept();data=b''
while len(data)<131072:
 part=c.recv(65536)
 if not part:break
 data+=part
c.sendall(peer[0].encode()+b'\\n'+data);c.close()
'''
            tcp=spawn(nsargs(ac,sys.executable,'-u','-c',tcp_server),'tcp.log');time.sleep(.2)
            tcp_probe='''import socket
s=socket.create_connection(('203.0.113.8',9998),5);payload=b'HG1!'*32768;s.sendall(payload);data=b''
while True:
 part=s.recv(65536)
 if not part:break
 data+=part
peer,echo=data.split(b'\\n',1);assert echo==payload;print(peer.decode(),len(echo))
'''
            check('TCP transfers 128 KiB each way with NAT and PPPoE MTU',
                  ns(client,sys.executable,'-c',tcp_probe).strip()=='198.51.100.42 131072')
            tcp.wait(timeout=5)
            # Give the AC a route to the private subnet so this checks the firewall.
            ns(ac,'ip','route','add','192.0.2.0/24','dev','ppp0')
            blocked=sp.run(nsargs(ac,'ping','-c','1','-W','1','192.0.2.100'),stdout=sp.PIPE,stderr=sp.PIPE)
            check('Unsolicited WAN to LAN is blocked',blocked.returncode!=0)
            ppp.terminate();ppp.wait(timeout=8)
            os.kill(int((tmp/'ac.pid').read_text()),15)
            wait_for(lambda:'ppp0' not in run('ip','-o','link'))
            time.sleep(.3)
            ppp=connect('198.51.100.43')
            check('PPPoE reconnect uses new NAT address',ns(client,sys.executable,'-c',probe).strip()=='198.51.100.43:hg1')
            ppp.terminate();ppp.wait(timeout=8);dns.terminate();dns.wait(timeout=5)
            run('ip','link','del','gpon0.20');ns(ac,'ip','link','del','ac0.20')
            run('nft','flush','ruleset')
            # Transparent bridge: no filtering, learning rewrites or VLAN list.
            run('ip','addr','flush','dev','eth0')
            run('ip','link','add','br-lan','type','bridge','vlan_filtering','0','mcast_snooping','0')
            for iface in ('eth0','gpon0'):run('ip','link','set',iface,'master','br-lan')
            run('ip','link','set','br-lan','up')
            run('ip','addr','add','192.0.2.1/24','dev','br-lan')
            ns(ac,'ip','addr','add','192.0.2.200/24','dev','ac0')
            ns(ac,'ip','route','replace','192.0.2.0/24','dev','ac0','src','192.0.2.200')
            check('Management guard control: GPON side can reach local IP before guard',
                  '0% packet loss' in ns(ac,'ping','-c','1','-W','1','192.0.2.1'))
            policy=(Path(SELF).parents[2]/'package/utils/tenda-hg1-port-policy/files/hg1-network').read_text()
            guard=policy.split("nft -f - <<'EOF'\n",1)[1].split('\nEOF',1)[0]
            try:
                run('nft','-f','-',input=guard+'\n')
            except RuntimeError as error:
                if 'Operation not supported' not in str(error):raise
                report['not_tested']=['Local kernel lacks NF_TABLES_BRIDGE: actual management guard needs a kernel with bridge nftables (included in HG1 image).']
            else:
                run('nft','-f','-',input=guard+'\n') # actual shipped guard is reloadable
                blocked=sp.run(nsargs(ac,'ping','-c','1','-W','1','192.0.2.1'),stdout=sp.PIPE,stderr=sp.PIPE)
                check('Actual passthrough guard blocks GPON access to management',blocked.returncode!=0)
                check('Passthrough management remains reachable from Ethernet',
                      '0% packet loss' in ns(client,'ping','-c','1','-W','1','192.0.2.1'))
            for src,srcdev,dst,dstdev,label in ((ac,'ac0',client,'client0','GPON to Ethernet'),
                                               (client,'client0',ac,'ac0','Ethernet to GPON')):
                result=tmp/('tags-'+str(src.pid)+'.json')
                rx=spawn(nsargs(dst,sys.executable,SELF,'--rx',dstdev,str(result)),'tags-rx-'+str(src.pid)+'.log')
                wait_for(lambda:Path(str(result)+'.ready').exists())
                ns(src,sys.executable,SELF,'--tx',srcdev)
                rx.wait(timeout=25)
                counts=json.loads(result.read_text())
                check(label+': all 4094 VIDs, PCP, DEI, VID0, QinQ and untagged bytes preserved',
                      rx.returncode==0 and counts['missing']==0 and counts['modified']==0)
                report.setdefault('vlan_cases',[]).append(counts)
            print(json.dumps(report,indent=2))
        except Exception:
            for log in tmp.glob('*.log'):
                print(log.name+':\n'+log.read_text()[-2500:],file=sys.stderr)
            raise
        finally:
            for p in reversed(children):
                if p.poll() is None:p.terminate()

if __name__=='__main__':
    if len(sys.argv)>1 and sys.argv[1]=='--rx':packet_receiver(sys.argv[2],sys.argv[3])
    elif len(sys.argv)>1 and sys.argv[1]=='--tx':packet_sender(sys.argv[2])
    else:lab()
