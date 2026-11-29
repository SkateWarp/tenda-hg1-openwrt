#!/usr/bin/env python3
"""Compile/test the real backend with external UCI, ubus and shadow fixtures.
No device access, flash paths, network reload or real credential changes.
"""
import http.client, http.server, json, os, pathlib, shutil, socket, ssl
import subprocess, tempfile, threading, time, urllib.error, urllib.request

pkg = pathlib.Path(__file__).resolve().parents[1]
checks = []
def check(condition, name):
    assert condition, name
    checks.append(name)

def free_port():
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0))
        return s.getsockname()[1]

with tempfile.TemporaryDirectory(prefix='ont-mongoose-') as tmp:
    root = pathlib.Path(tmp)
    clock_exe = root/'clock-test'
    subprocess.run(['cc','-Os','-ffunction-sections','-fdata-sections','-DONT_OPENWRT_PORT',
                    '-I'+str(pkg/'src'),str(pkg/'src/mongoose.c'),str(pkg/'tests/clock_fixture.c'),
                    '-Wl,--gc-sections,--wrap=clock_gettime,--wrap=gettimeofday','-o',str(clock_exe)],check=True)
    subprocess.run([str(clock_exe)],check=True,timeout=5)
    check(True,'Mongoose 7.23 uses monotonic time independent of wall-clock synchronization')
    for d in ['proc/sys/kernel','sys/class/net/eth0','sys/module/luna_gpon/parameters','etc/ont','tmp','var/run']:
        (root/d).mkdir(parents=True,exist_ok=True)
    (root/'proc/gpon_health').write_text('driver_ready: 1\nactivation_ready: 0\ninit_error: -22\nonu_state: 1\nlos: -1\noptics_backend: RTL8290B\n')
    (root/'proc/sys/kernel/hostname').write_text('qualification-hg1\n')
    (root/'proc/uptime').write_text('1234.56 0\n')
    (root/'proc/meminfo').write_text('MemTotal: 32768 kB\nMemAvailable: 12000 kB\n')
    (root/'etc/openwrt_version').write_text('qualification\n')
    (root/'sys/class/net/eth0/address').write_text('02:00:00:00:00:01\n')
    (root/'sys/module/luna_gpon/parameters/onu_sn').write_text('TEST00000001\n')
    state = root/'uci-state.json'
    state.write_text(json.dumps({'network.lan.ipaddr':'192.168.1.1','network.lan.netmask':'255.255.255.0','system.@system[0].hostname':'qualification-hg1','ont_mongoose.main.port':'80'}))
    uci = root/'uci'
    uci.write_text('#!/usr/bin/env python3\nimport json,sys\nfrom pathlib import Path\np=Path('+repr(str(state))+')\ns=json.loads(p.read_text())\na=sys.argv[1:]\nif a[0]=="-q":a=a[1:]\nif a[0]=="get":\n if a[1]=="network.wan.username":\n  import os,time;os.close(1);time.sleep(5);sys.exit(1)\n if a[1] not in s:sys.exit(1)\n print(s[a[1]])\nelif a[0]=="set":\n k,v=a[1].split("=",1);s[k]=v;p.write_text(json.dumps(s))\nelif a[0]!="commit":sys.exit(1)\n')
    uci.chmod(0o755)
    ubus=root/'ubus';ubus.write_text('#!/bin/sh\nprintf \'{"up":false,"proto":"none","ipv4-address":[]}\\n\'\n');ubus.chmod(0o755)
    defs={'ONT_ROOT':str(root),'UCI_BIN':str(uci),'UBUS_BIN':str(ubus),'HG1_NETWORK_BIN':str(ubus),'WWW_ROOT':str(pkg/'www'),
          'ONT_TLM_TEST_FILE':str(root/'var/run/tlm-test'),'ONT_TLM_STATUS_FILE':str(root/'tmp/tlm-status'),
          'DIAG_OUT':str(root/'tmp/diag.out'),'TLS_CERT_PATH':str(root/'cert.pem'),'TLS_KEY_PATH':str(root/'key.pem')}
    exe=root/'ont-httpd'
    cmd=['cc','-Os','-ffunction-sections','-fdata-sections','-Wall','-Wextra','-Wno-unused-parameter',
         '-DDIAG_DEADLINE=1','-DMG_MAX_RECV_SIZE=16384','-DONT_OPENWRT_PORT','-DMG_TLS=MG_TLS_BUILTIN','-DMG_ENABLE_IPV6=1','-Dgetspnam=fixture_getspnam']
    cmd += ['-D'+k+'="'+v+'"' for k,v in defs.items()]
    cmd += [str(pkg/'src'/s) for s in ['main.c','mongoose.c','diag.c','netvalidate.c','apmib_openwrt.c']]
    cmd += [str(pkg/'tests/auth_fixture.c'),'-Wl,--gc-sections','-lcrypt','-o',str(exe)]
    subprocess.run(cmd,check=True)
    port=free_port(); base=f'http://127.0.0.1:{port}'; cookie='';csrf=''
    log=(root/'server.log').open('w')
    ping=root/'ping';ping.write_text('#!/usr/bin/env python3\nimport time\ntime.sleep(5)\n');ping.chmod(0o755)
    env=dict(os.environ);env['PATH']=str(root)+os.pathsep+env.get('PATH','')
    proc=subprocess.Popen([str(exe),base],stdout=log,stderr=log,env=env)
    def req(path, method='GET', data=None, use_csrf=True, raw=False):
        payload=(data if raw else json.dumps(data).encode()) if data is not None else None
        h={'Content-Type':'application/octet-stream' if raw else 'application/json'}
        if cookie:h['Cookie']=cookie
        if csrf and use_csrf:h['X-CSRF-Token']=csrf
        request=urllib.request.Request(base+path,data=payload,method=method,headers=h)
        try:r=urllib.request.urlopen(request,timeout=4)
        except urllib.error.HTTPError as e:r=e
        body=r.read()
        try:body=json.loads(body)
        except (ValueError,UnicodeDecodeError):pass
        return r.status,body,r.headers
    try:
        for _ in range(100):
            try:req('/api/devinfo');break
            except OSError:time.sleep(.05)
        check(req('/api/status/system')[0]==401,'unauthenticated status denied')
        check(req('/api/status/calibration')[0]==401,'unauthenticated calibration status denied')
        conn=http.client.HTTPConnection('127.0.0.1',port,timeout=3)
        conn.putrequest('POST','/api/login');conn.putheader('Content-Length','1048576');conn.endheaders()
        check(conn.getresponse().status==413,'oversized body rejected before receipt and auth');conn.close()
        conn=http.client.HTTPConnection('127.0.0.1',port,timeout=3)
        conn.putrequest('POST','/api/login');conn.putheader('Transfer-Encoding','chunked');conn.endheaders()
        check(conn.getresponse().status==413,'chunked upload rejected without buffering');conn.close()
        code,body,h=req('/api/login','POST',{'user':'admin','pass':'incorrect'})
        check(code==401,'invalid password denied')
        code,body,h=req('/api/login','POST',{'user':'admin','pass':'qualification-test-password'})
        check(code==200 and body['role']=='admin','shadow authentication and admin alias')
        cookie=h['Set-Cookie'].split(';')[0];csrf=body['csrf']
        check('HttpOnly' in h['Set-Cookie'] and 'SameSite=Strict' in h['Set-Cookie'],'secure session attributes')
        code,body,_=req('/api/status/capabilities')
        check(code==200 and body['firmware_upgrade'] is False,'explicit capabilities')
        code,body,_=req('/api/status/system')
        check(code==200 and body['uptime_s']==1234 and body['mem_free_kb']==12000,'system reads actual proc fixtures')
        check(body['bank']=='unknown','bank unknown without a validated HG1 partition map')
        (root/'tmp/sysinfo').mkdir();(root/'tmp/sysinfo/board_name').write_text('tenda,hg1')
        labels=['boot','env','env2','config','k0','r0','k1','r1'];sizes=[0x40000,0x2000,0x2000,0x32000,0x140000,0x285000,0x140000,0x285000]
        (root/'proc/mtd').write_text(''.join(f'mtd{i}: {size:08x} 00001000 "{label}"\n' for i,(label,size) in enumerate(zip(labels,sizes))))
        (root/'proc/cmdline').write_text('console=ttyS0 root=31:5 ro')
        check(req('/api/status/system')[1]['bank']=='A','bank A requires exact HG1 layout and root minor 5')
        (root/'proc/cmdline').write_text('console=ttyS0 root=31:7 ro')
        check(req('/api/status/system')[1]['bank']=='B','bank B requires exact HG1 layout and root minor 7')
        (root/'proc/cmdline').write_text('console=ttyS0 root=31:50 ro')
        check(req('/api/status/system')[1]['bank']=='unknown','bank parsing rejects root minor prefix matches')
        single_sizes=[0x40000,0x2000,0x2000,0x32000,0x20a000,0x580000]
        (root/'proc/mtd').write_text(''.join(f'mtd{i}: {size:08x} 00001000 "{labels[i]}"\n' for i,size in enumerate(single_sizes)))
        (root/'proc/cmdline').write_text('console=ttyS0 root=31:5 ro')
        check(req('/api/status/system')[1]['bank']=='single','single-slot layout is identified without inventing an alternate bank')
        (root/'proc/cmdline').write_text('root=31:7 ro')
        check(req('/api/status/system')[1]['bank']=='unknown','single-slot layout cannot boot bank B')
        shared_parts = list(zip(labels[:5], single_sizes[:5]))
        for root_size, overlay_size, expected in ((0x480000, 0x100000, 'single'),
                (0x3e0000, 0x1a0000, 'single'), (0x3e0000, 0x100000, 'unknown')):
            parts = shared_parts + [('r0', root_size), ('rootfs_data', overlay_size)]
            (root/'proc/mtd').write_text(''.join(
                f'mtd{i}: {size:08x} 00001000 "{label}"\n'
                for i,(label,size) in enumerate(parts)))
            (root/'proc/cmdline').write_text('root=31:5 ro')
            check(req('/api/status/system')[1]['bank']==expected,
                  f'persistent NOR layout r0={root_size:x} overlay={overlay_size:x}')
        code,body,_=req('/api/status/omci')
        check(code==200 and body['state']=='O1' and body['los'] is None and body['mib_sync'] is None,'unknown LOS and MIB sync remain null')
        health=(root/'proc/gpon_health').read_text();(root/'proc/gpon_health').unlink()
        code,body,_=req('/api/status/omci')
        check(code==200 and body['state_raw'] is None and body['init_error'] is None,'missing GPON driver never reports successful initialization')
        (root/'proc/gpon_health').write_text(health)
        for bad_health in ['', 'driver_ready: 1\n', health.replace('los: -1', 'los: 2'), health+'driver_ready: 0\n', health+'x'*1100]:
            (root/'proc/gpon_health').write_text(bad_health)
            body=req('/api/status/omci')[1]
            check(body['state_raw'] is None and body['driver_ready'] is None and body['init_error'] is None,
                  'malformed GPON health remains unknown: '+repr(bad_health[:24]))
        (root/'proc/gpon_health').write_text(health)
        mounts=root/'proc/mounts'
        flash = '/dev/mtdblock6 /overlay jffs2 rw,noatime 0 0\n'
        active = 'overlayfs:/overlay / overlay rw,lowerdir=/,upperdir=/overlay/upper,workdir=/overlay/work 0 0\n'
        fallback = (flash +
                    'overlayfs:/overlay /rom overlay ro,lowerdir=/,upperdir=/overlay/upper 0 0\n'
                    'tmpfs /tmp/root tmpfs rw,mode=755 0 0\n'
                    'overlayfs:/tmp/root / overlay rw,lowerdir=/,upperdir=/tmp/root/upper 0 0\n')
        for table, expected in [
            (flash + active, True),
            (fallback, False),
            (active + flash.replace('rw,', 'ro,'), False),
            (flash + active.replace('/overlay/upper,', '/overlay/upper-old,'), False),
            (flash + active + 'tmpfs /etc/config/gpon tmpfs rw 0 0\n', False),
            (flash + active + 'tmpfs /tmp tmpfs rw 0 0\n', True),
            (fallback + '/dev/mtdblock6 /etc/config jffs2 rw 0 0\n', True),
        ]:
            mounts.write_text(table)
            check(req('/api/status/system')[1]['configuration_persistent'] is expected,
                  'configuration writes follow the active mount')
        mounts.unlink()
        check(req('/api/status/system')[1]['configuration_persistent'] is None,'missing storage status remains unknown')
        status_file=root/'var/run/hg1-optics-status.json'
        body=req('/api/status/calibration')[1]
        check(body['summary_available'] is False and body['plan_valid'] is None and body['digital_profile_staged'] is None,
              'absent calibration summary remains unknown')
        check(body['gpon_hold'] is None and body['guards_requested'] is None,'missing guard parameters remain unknown')
        for guard in ['gpon_hold','laser_off','skip_bosa']:
            (root/'sys/module/luna_gpon/parameters'/guard).write_text('Y\n')
        plan={'schema':1,'adapter':'rtl8290b-hg1-v1','plan_valid':True,'digital_profile_staged':False,
              'stage':'plan-ready','reason':'plan-valid'}
        status_file.write_text(json.dumps(plan))
        body=req('/api/status/calibration')[1]
        check(body['summary_available'] and body['plan_valid'] and body['digital_profile_staged'] is False,
              'valid factory plan is distinguished from digital staging')
        check(body['guards_requested'] and body['activation_ready'] is False and body['hardware_qualified'] is False
              and body['optical_calibration_applied'] is None and body['activation_supported'] is True
              and body['ddm_available'] is None and body['los'] is None,'plan validity never implies optical activation or measurement')
        check(body['activation_blocker']=='runtime-unavailable',
              'missing runtime is distinct from a validated factory plan')
        staged=dict(plan,stage='staged',reason='staged-guarded',digital_profile_staged=True)
        status_file.write_text(json.dumps(staged));body=req('/api/status/calibration')[1]
        check(body['digital_profile_staged'] and body['optical_calibration_applied'] is None,
              'digital staging never claims optical calibration applied')
        runtime_path=root/'proc/hg1_optics'
        runtime={'schema':1,'running':1,'error':0,'cold_configured':1,'post_cold_configured':1,
                 'fsu_pending':0,'valid_channels':31,'temperature_q8':6400,'vcc_100uv':33000,
                 'bias_2ua':6000,'tx_power_01uw':15000,'rx_power_01uw':100,'tx_cdbm':176,'rx_cdbm':-2000,
                 'age_ms':[4000,1000,4000,1000,1000]}
        runtime_path.write_text(json.dumps(runtime));body=req('/api/status/optical')[1]
        check(body['available'] and body['temp_c']==25 and body['volt']==3.3 and body['bias_ma']==12
              and body['tx_dbm']==1.76 and body['rx_dbm']==-20,'cached optical channel units')
        body=req('/api/status/calibration')[1]
        check(body['optical_calibration_applied'] and body['ddm_available'] and body['activation_blocker']=='none',
              'kernel runtime reports applied calibration independently of plan')
        runtime_path.write_text(json.dumps(dict(runtime,age_ms=[16000,1000,16000,1000,16000])))
        body=req('/api/status/optical')[1]
        check(body['temp_c'] is None and body['bias_ma'] is None and body['rx_dbm'] is None and body['volt']==3.3,
              'each expired channel is withheld independently')
        for mutation in [dict(error=-5),dict(running=0),dict(cold_configured=0),dict(post_cold_configured=0),
                         dict(schema=2),dict(valid_channels=32),dict(tx_power_01uw=-1),dict(age_ms=[None]*5)]:
            runtime_path.write_text(json.dumps(dict(runtime,**mutation)));body=req('/api/status/optical')[1]
            check(not body['available'] and all(body[k] is None for k in ('rx_dbm','tx_dbm','temp_c','volt','bias_ma')),
                  'invalid or failed optical runtime withholds measurements: '+str(mutation))
        runtime_path.unlink()
        (root/'proc/gpon_health').write_text(health.replace('activation_ready: 0','activation_ready: 1'))
        (root/'sys/module/luna_gpon/parameters/laser_off').write_text('N\n')
        body=req('/api/status/calibration')[1]
        check(body['activation_ready'] is True and body['laser_off'] is False and body['guards_requested'] is False,
              'unexpected driver activation and disabled guard are visible, not overridden by policy')
        (root/'proc/gpon_health').write_text(health)
        (root/'sys/module/luna_gpon/parameters/laser_off').write_text('Y\n')
        for label,bad in [
            ('bad adapter',json.dumps(dict(plan,adapter='other'))),
            ('duplicate key',json.dumps(plan)[:-1]+',"plan_valid":false}'),
            ('missing field',json.dumps({k:v for k,v in plan.items() if k!='stage'})),
            ('oversized report',json.dumps(plan)+' '*1200),
            ('trailing data',json.dumps(plan)+'{}'),
            ('embedded NUL',json.dumps(plan)+'\0'),
            ('invalid JSON',json.dumps(plan).replace(',', '',1)),
            ('unknown field',json.dumps(dict(plan,password='MUST-NOT-LEAK'))),
            ('private reason',json.dumps(dict(plan,reason='MUST-NOT-LEAK'))),
            ('contradictory stage',json.dumps(dict(plan,stage='staged'))),
            ('invalid bool',json.dumps(dict(plan,plan_valid=1))),
            ('invalid schema',json.dumps(dict(plan,schema=10)))]:
            status_file.write_text(bad);body=req('/api/status/calibration')[1]
            check(body['summary_available'] is False and body['plan_valid'] is None and
                  body['digital_profile_staged'] is None and body['reason']=='invalid-status' and
                  'MUST-NOT-LEAK' not in json.dumps(body),'calibration report rejected: '+label)
        status_file.unlink();os.mkfifo(status_file)
        started=time.monotonic();body=req('/api/status/calibration')[1]
        check(body['summary_available'] is False and time.monotonic()-started<1,'special status file cannot block event loop')
        status_file.unlink();status_file.write_text(json.dumps(plan))
        saved_cookie,saved_csrf=cookie,csrf
        code,body,h=req('/api/login','POST',{'user':'user','pass':'qualification-test-password'})
        check(code==200 and body['role']=='user','limited user fixture authenticated')
        cookie=h['Set-Cookie'].split(';')[0];csrf=body['csrf']
        check(req('/api/status/calibration')[0]==200,'limited role can inspect non-secret calibration status')
        check(req('/api/action','POST',{'action':'optical_activate'})[0]>=400,'limited role cannot activate optics')
        cookie,csrf=saved_cookie,saved_csrf
        code,body,_=req('/api/status/optical')
        check(code==200 and body['rx_dbm'] is None and body['available'] is False,'unavailable DDM never fabricated')
        code,body,_=req('/api/status/gpon_diag')
        check(code==200 and body['state_raw']==1 and body['alarm_los'] is None,'telemetry GPON health data')
        code,body,_=req('/api/action','POST',{'action':'factory_reset'},False)
        check(code==403,'CSRF rejected before action')
        for action in ['factory_reset','reboot','fw_upgrade','gpon_set_ploam','omci_reprovision','zrvboot_recovery','optical_activate','calibration_apply']:
            check(req('/api/action','POST',{'action':action})[0]>=400,'unsupported action fails: '+action)
        check(req('/api/fw_upgrade','POST',b'not-a-firmware',raw=True)[0]==501,'firmware rejected before staging')
        check(req('/api/cfg','POST',{'key':'lan.mask','val':'255.0.255.0'})[0]==400,'invalid subnet rejected')
        check(req('/api/cfg','POST',{'key':'lan.ip','val':'192.168.1.1;reboot'})[0]==400,'network command injection rejected')
        check(req('/api/cfg','POST',{'key':'wan.device','val':'gpon0;reboot'})[0]==400,'device-name injection rejected')
        check(req('/api/cfg','POST',{'key':'lan.ip','val':'192.168.2.1'})[0]==200,'UCI LAN stage accepted')
        check(json.loads(state.read_text())['network.lan.ipaddr']=='192.168.2.1','UCI argv exact value verified')
        check(req('/api/cfg','POST',{'key':'wan.mode','val':'pppoe'})[0]==200,'PPPoE protocol accepted')
        cfg=json.loads(state.read_text())
        check(cfg['network.wan.proto']=='pppoe' and cfg['network.wan.auto']=='1','PPPoE selection re-enables the WAN')
        for value in ['-1','4095','20;reboot','1.5','999999999999999999999999']:
            check(req('/api/cfg','POST',{'key':'wan.vlan','val':value})[0]==400,'invalid WAN VLAN rejected: '+value)
        check(req('/api/cfg','POST',{'key':'wan.vlan','val':'20'})[0]==200,'tagged PPPoE device accepted')
        check(json.loads(state.read_text())['network.wan.device']=='gpon0.20','VLAN maps to the GPON lower device')
        check(req('/api/cfg?key=wan.vlan')[1]['val']=='20','WAN VLAN can be read back')
        check(req('/api/cfg','POST',{'key':'wan.vlan','val':'0'})[0]==200,'untagged PPPoE accepted')
        check(json.loads(state.read_text())['network.wan.device']=='gpon0','zero VLAN selects bare GPON')
        for value in ['575','1493','1492junk','-1']:
            check(req('/api/cfg','POST',{'key':'wan.mtu','val':value})[0]==400,'invalid PPP MTU rejected: '+value)
        check(req('/api/cfg','POST',{'key':'wan.mtu','val':'1492'})[0]==200,'PPPoE MTU accepted')
        check(req('/api/cfg','POST',{'key':'wan.mode','val':'none'})[0]==200,'disabled WAN protocol accepted')
        check(json.loads(state.read_text())['network.wan.auto']=='0','disabled WAN does not autostart')
        for key,valid,invalid in [('hg1.mode','passthrough','hybrid'),('hg1.acceleration','hardware','yes'),('wan.ipv6','auto','maybe')]:
            check(req('/api/cfg','POST',{'key':key,'val':invalid})[0]==400,'invalid datapath enum rejected: '+key)
            check(req('/api/cfg','POST',{'key':key,'val':valid})[0]==200,'datapath selection accepted: '+key)
            check(req('/api/cfg?key='+key)[1]['val']==valid,'datapath selection readback: '+key)
        started=time.monotonic()
        check(req('/api/cfg?key=wan.username')[0]==404 and time.monotonic()-started<3.5,'UCI stdout-closed child still obeys deadline')
        check(req('/api/diag','POST',{'tool':'ping','target':'127.0.0.1'})[0]==200,'first diagnostic started')
        check(req('/api/diag','POST',{'tool':'ping','target':'127.0.0.1'})[0]==503,'concurrent diagnostic refused')
        time.sleep(1.3)
        check(req('/api/diag_progress')[1]['running'] is False,'diagnostic deadline independent of browser polling')
        check(req('/')[0]==200,'original UI served')
        check(b'Experimental OpenWrt HG1' in req('/openwrt-port.js')[1],'qualification UI capability notice served')
        received=[]
        class Collector(http.server.BaseHTTPRequestHandler):
            def do_POST(self):
                received.append(json.loads(self.rfile.read(int(self.headers['Content-Length']))))
                self.send_response(200);self.end_headers();self.wfile.write(b'OK')
            def log_message(self,*args):pass
        server=http.server.HTTPServer(('127.0.0.1',0),Collector)
        threading.Thread(target=server.serve_forever,daemon=True).start()
        (root/'etc/ont/telemetry.conf').write_text(f'ENABLED=1\nHOST=127.0.0.1\nPORT={server.server_port}\nRUTA=/\nPOLL=1\nHEARTBEAT=1\nSN=TEST00000001\n')
        for _ in range(80):
            if received:break
            time.sleep(.1)
        check(bool(received),'HTTP telemetry delivered to local collector')
        check(received[0].get('state_raw')==1 and received[0].get('rx_dbm') is None,'telemetry preserves measured state and unknown optical fields')
        server.shutdown();server.server_close()
    finally:
        proc.terminate();proc.wait(timeout=5);log.close()
    # TLS uses a fresh test-only key; no shipping or device key is imported.
    subprocess.run(['openssl','req','-x509','-newkey','ec','-pkeyopt','ec_paramgen_curve:P-256','-nodes',
                    '-keyout',str(root/'key.pem'),'-out',str(root/'cert.pem'),'-days','1','-subj','/CN=localhost'],
                   check=True,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
    tlsport=free_port();tlsproc=subprocess.Popen([str(exe),f'https://127.0.0.1:{tlsport}'],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
    try:
        for _ in range(100):
            try:
                response=urllib.request.urlopen(f'https://127.0.0.1:{tlsport}/api/devinfo',context=ssl._create_unverified_context(),timeout=2)
                check(response.status==200,'Mongoose built-in TLS handshake');break
            except OSError:time.sleep(.05)
        else:raise AssertionError('TLS did not start')
    finally:tlsproc.terminate();tlsproc.wait(timeout=5)
    result={'checks_passed':len(checks),'checks':checks,'host_binary_bytes':exe.stat().st_size,'hardware_tested':False,'flash_writes':False}
    print(json.dumps(result,indent=2))
