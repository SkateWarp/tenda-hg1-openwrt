#!/usr/bin/env python3
"""Independent Ethernet byte oracle for installed HG1 VLAN translation rules."""
import json
from pathlib import Path
import socket
import struct
import sys
import time

TPIDS={'802.1Q':0x8100,'802.1ad':0x88a8}

def suite(direction):
    rules=[];pairs=[]
    def add(depth,outer,op,inner=None,outer_proto='802.1ad',inner_proto='802.1Q',new=300):
        r=dict(enabled='1',direction=direction,depth=str(depth),operation=op,outer_proto=outer_proto,
               outer_vid=str(outer),inner_proto=inner_proto,new_vid=str(new),new_proto='802.1ad',new_priority='5')
        if inner is not None:r['inner_vid']=str(inner)
        rules.append(r)
        return r
    def frame(tags,seq):
        return bytes.fromhex('020000000002020000000001')+b''.join(struct.pack('!HH',p,t) for p,t in tags)+struct.pack('!H',0x88b5)+b'HG1VLAN'+struct.pack('!I',seq)+bytes(70)
    def case(tags,out):
        seq=len(pairs);pairs.append([frame(tags,seq).hex(),frame(out,seq).hex()])
    for proto in TPIDS:
        tpid=TPIDS[proto]
        add(1,100,'retag_outer',outer_proto=proto,new=200)
        add(1,101,'pop_outer',outer_proto=proto)
        add(1,105,'push_outer',outer_proto=proto,new=500)
        for bits in range(16):
            priority=bits<<12
            case([(tpid,priority|100)],[(tpid,priority|200)])
            case([(tpid,priority|101)],[])
            case([(tpid,priority|105)],[(0x88a8,0xa000|500),(tpid,priority|105)])
        for inner_proto in TPIDS:
            ipid=TPIDS[inner_proto]
            add(2,103,'retag_inner',inner=20,outer_proto=proto,inner_proto=inner_proto,new=30)
            for obits in range(16):
                for ibits in range(16):
                    case([(tpid,(obits<<12)|103),(ipid,(ibits<<12)|20)],
                         [(tpid,(obits<<12)|103),(ipid,(ibits<<12)|30)])
            case([(tpid,103),(ipid,21)],[(tpid,103),(ipid,21)]) # unmatched customer VLAN
            case([(tpid,103),(ipid,20),(0x8100,99)],[(tpid,103),(ipid,20),(0x8100,99)])
    for inner_proto in TPIDS:
        ipid=TPIDS[inner_proto]
        add(2,102,'pop_outer',inner_proto=inner_proto)
        add(2,104,'pop_retag_inner',inner=20,inner_proto=inner_proto,new=40)
        for inner in (0,1,20,21,100,4094):
            for bits in range(16):
                case([(0x88a8,0xf000|102),(ipid,(bits<<12)|inner)],[(ipid,(bits<<12)|inner)])
        for bits in range(16):
            case([(0x88a8,0xf000|104),(ipid,(bits<<12)|20)],[(ipid,(bits<<12)|40)])
    add(0,0,'push_outer',new=600)
    case([],[(0x88a8,0xa000|600)])
    case([(0x8100,0xf000|4094)],[(0x8100,0xf000|4094)])
    assert len(rules)==15
    return rules,pairs

def multicast_suite(direction):
    rules = [
        dict(enabled='1', direction=direction, destination='ipv4_multicast',
             depth='1', outer_proto='802.1Q', outer_vid='300', operation='retag_outer', new_vid='310'),
        dict(enabled='1', direction=direction, destination='ipv6_multicast',
             depth='2', outer_proto='802.1ad', outer_vid='301', inner_proto='802.1Q',
             inner_vid='21', operation='retag_inner', new_vid='22'),
    ]
    pairs = []
    for dest in ('01005e7f1234', '01005e801234', '333300001234', '020000000002', 'ffffffffffff'):
        old4 = [(0x8100, 0xf000 | 300)]
        new4 = [(0x8100, 0xf000 | 310)] if dest == '01005e7f1234' else old4
        old6 = [(0x88a8, 0xa000 | 301), (0x8100, 0xb000 | 21)]
        new6 = [(0x88a8, 0xa000 | 301), (0x8100, 0xb000 | 22)] if dest == '333300001234' else old6
        for original, expected in ((old4,new4),(old6,new6)):
            header = bytes.fromhex(dest + '020000000001')
            payload = b'\x88\xb5HG1VLAN' + struct.pack('!I', len(pairs)) + bytes(70)
            pairs.append([(header + b''.join(struct.pack('!HH', *tag) for tag in tags) + payload).hex()
                          for tags in (original,expected)])
    return rules, pairs

def stack_suite(direction):
    rules = [dict(enabled='1', direction=direction, depth='2', outer_proto='802.1ad',
                  outer_vid='330', inner_proto='802.1Q', inner_vid='22', operation='pop_all'),
             dict(enabled='1', direction=direction, depth='0', operation='push_qinq',
                  new_proto='802.1ad', new_vid='331', new_priority='5',
                  new_inner_proto='802.1Q', new_inner_vid='23', new_inner_priority='3')]
    pairs = []
    for index, (source, target) in enumerate((
            ([(0x88a8, 0xf000 | 330), (0x8100, 0x7000 | 22)], []),
            ([], [(0x88a8, 0xa000 | 331), (0x8100, 0x6000 | 23)]),
            ([(0x88a8, 330), (0x8100, 21)], [(0x88a8, 330), (0x8100, 21)]))):
        header = bytes.fromhex('020000000002020000000001')
        payload = b'\x88\xb5HG1VLAN' + struct.pack('!I', index) + bytes(70)
        pairs.append([(header + b''.join(struct.pack('!HH', *tag) for tag in tags) + payload).hex()
                      for tags in (source, target)])
    return rules, pairs

def bridge_suite(direction, *, translated=False, enabled=True, bridge_vid=400, blocked_qinq=None):
    pairs = []

    def add(tags, expected):
        def ethernet(values):
            addresses = ('020000000002', '01005e123456', '333300001234', 'ffffffffffff')
            destination = addresses[len(pairs) % len(addresses)]
            header = bytes.fromhex(destination + '020000000001')
            payload = b'\x88\xb5HG1VLAN' + struct.pack('!I', len(pairs)) + bytes(70)
            return (header + b''.join(struct.pack('!HH', *tag) for tag in values) + payload).hex()

        pairs.append([ethernet(tags), ethernet(expected) if expected is not None and enabled else None])

    if blocked_qinq:
        outer, inner = blocked_qinq
        add([(0x88a8, outer), (0x8100, inner)], None)
    for vid in (20, 40, 60, 70, 401 if bridge_vid == 400 else 400):
        add([(0x8100, vid)], None)
    add([], None)
    for bits in range(16):
        ingress = 801 if translated and direction == 'downstream' else bridge_vid
        egress = 801 if translated and direction == 'upstream' else bridge_vid
        add([(0x8100, bits << 12 | ingress)], [(0x8100, bits << 12 | egress)])
        qinq = [(0x88a8, bits << 12 | bridge_vid), (0x8100, (15 - bits) << 12 | 17)]
        add(qinq, qinq)
    return pairs

def receive(iface, source, destination):
    pairs=json.loads(Path(source).read_text());expected={b for a,b in pairs if b is not None};received=set();modified=0
    s=socket.socket(socket.AF_PACKET,socket.SOCK_RAW,socket.htons(3));s.setsockopt(263,8,1)
    s.setsockopt(socket.SOL_SOCKET,socket.SO_RCVBUF,4*1024*1024);s.bind((iface,0));s.settimeout(1)
    Path(destination+'.ready').touch();deadline=time.monotonic()+(35 if expected else 2)
    while time.monotonic()<deadline and (not expected or not expected <= received):
        try:data,anc,flags,addr=s.recvmsg(65535,128)
        except socket.timeout:continue
        if b'HG1VLAN' not in data:continue
        for level,kind,buf in anc:
            if level==263 and kind==8 and len(buf)>=20:
                status,length,snaplen,mac,net,tci,tpid=struct.unpack('IIIHHHH',buf[:20])
                if status & 16:data=data[:12]+struct.pack('!HH',tpid if status & 64 else 0x8100,tci)+data[12:]
        value=data.hex();received.add(value)
        if value not in expected:modified+=1
    result=dict(expected=len(expected),received=len(received),missing=len(expected-received),modified=modified,
                missing_examples=sorted(expected-received)[:4],unexpected_examples=sorted(received-expected)[:4])
    Path(destination).write_text(json.dumps(result,indent=2)+'\n');return not result['missing'] and not modified

def send(iface,source):
    s=socket.socket(socket.AF_PACKET,socket.SOCK_RAW);s.bind((iface,0))
    for index,(data,expected) in enumerate(json.loads(Path(source).read_text())):
        s.send(bytes.fromhex(data))
        if index%8==0:time.sleep(.008)

if __name__=='__main__':
    if sys.argv[1]=='rx':sys.exit(0 if receive(*sys.argv[2:]) else 1)
    elif sys.argv[1]=='tx':send(*sys.argv[2:])
