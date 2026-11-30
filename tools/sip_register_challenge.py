#!/usr/bin/env python3
"""One closed-lab REGISTER Digest exchange through the installed SIP proxy."""
import hashlib
import secrets
import socket
import time
from urllib.request import parse_http_list, parse_keqv_list

from qemu_sip_proxy import LAN_PEER, LAN_DEVICE, REGISTRAR, VOICE_DEVICE, message, request, answer


def header(packet, name):
    lines = packet.decode('ascii').split('\r\n\r\n', 1)[0].split('\r\n')[1:]
    return [v.strip() for line in lines for k, _, v in [line.partition(':')]
            if k.lower() == name.lower()]


def digest_fields(value):
    scheme, fields = value.split(' ', 1)
    assert scheme.lower() == 'digest'
    parts = parse_http_list(fields)
    values = parse_keqv_list(parts)
    assert len(values) == len(parts)
    return values


def receive(sock, expected_peer, call_id):
    deadline = time.monotonic() + 12
    while True:
        remaining = deadline - time.monotonic()
        assert remaining > 0, 'timed out waiting for this REGISTER transaction'
        sock.settimeout(remaining)
        packet, peer = sock.recvfrom(8192)
        if header(packet, 'Call-ID') == [call_id]:
            assert peer == expected_peer, peer
            return packet


def challenge_tests(report):
    # Public fixture account. This code never consults router or account settings.
    user, password = '3001', 'public-sip-lab-password'
    realm = 'voice.example.invalid'
    nonce, cnonce = secrets.token_hex(16), secrets.token_hex(12)
    call_id = 'lab-digest-' + secrets.token_hex(8)
    nc, uri = '00000001', f'sip:{REGISTRAR}:15060'
    proxy_lan, proxy_voice = (LAN_DEVICE, 15050), (VOICE_DEVICE, 15050)

    def h(s):
        return hashlib.sha256(s.encode('ascii')).hexdigest()

    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as client, \
            socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as registrar:
        client.bind((LAN_PEER, 17000))
        registrar.bind((REGISTRAR, 15060))
        first = request('REGISTER', call_id)
        client.sendto(first, proxy_lan)
        initial = receive(registrar, proxy_voice, call_id)
        assert initial.split(b'\r\n', 1)[0].decode() == f'REGISTER {uri} SIP/2.0'
        assert header(initial, 'CSeq') == ['1 REGISTER'] and not header(initial, 'Authorization')
        rows = ['SIP/2.0 401 Unauthorized']
        for line in answer(initial).decode('ascii').split('\r\n')[1:]:
            if line.partition(':')[0].lower() in ('via', 'from', 'to', 'call-id', 'cseq'):
                rows.append(line)
        rows.append(f'WWW-Authenticate: Digest realm="{realm}", nonce="{nonce}", algorithm=SHA-256, qop="auth"')
        registrar.sendto(message(rows), proxy_voice)
        challenge = receive(client, proxy_lan, call_id)
        assert challenge.startswith(b'SIP/2.0 401 ') and header(challenge, 'CSeq') == ['1 REGISTER']
        value, = header(challenge, 'WWW-Authenticate')
        c = digest_fields(value)
        assert (c['realm'], c['nonce'], c['algorithm'].upper(), c['qop']) == (realm, nonce, 'SHA-256', 'auth')
        ha1 = h(f'{user}:{c["realm"]}:{password}')
        response = h(f'{ha1}:{c["nonce"]}:{nc}:{cnonce}:auth:{h("REGISTER:" + uri)}')
        auth = (f'Authorization: Digest username="{user}", realm="{c["realm"]}", '
                f'nonce="{c["nonce"]}", uri="{uri}", algorithm=SHA-256, response="{response}", '
                f'qop=auth, nc={nc}, cnonce="{cnonce}"')
        rows = first.decode('ascii').split('\r\n\r\n', 1)[0].split('\r\n')
        rows = [line for line in rows if not line.lower().startswith('content-length:')]
        rows = [line.replace('CSeq: 1 REGISTER', 'CSeq: 2 REGISTER')
                .replace(f'branch=z9hG4bK-{call_id};', f'branch=z9hG4bK-{call_id}-retry;') for line in rows]
        client.sendto(message(rows + [auth]), proxy_lan)
        retry = receive(registrar, proxy_voice, call_id)
        method, observed_uri, version = retry.split(b'\r\n', 1)[0].decode().split()
        assert (method, observed_uri, version) == ('REGISTER', uri, 'SIP/2.0')
        assert header(retry, 'CSeq') == ['2 REGISTER']
        value, = header(retry, 'Authorization')
        a = digest_fields(value)
        assert (a['username'], a['realm'], a['nonce'], a['uri'], a['qop'],
                a['algorithm'].upper(), a['nc'], a['cnonce']) == (user, realm, nonce, observed_uri, 'auth',
                                                                'SHA-256', nc, cnonce)
        expected = h(':'.join((h(':'.join((a['username'], realm, password))), nonce, a['nc'],
                               a['cnonce'], a['qop'], h(':'.join((method, observed_uri))))))
        assert secrets.compare_digest(a['response'], expected), 'registrar rejected REGISTER digest'
        registrar.sendto(answer(retry), proxy_voice)
        final = receive(client, proxy_lan, call_id)
        assert final.startswith(b'SIP/2.0 200 ') and header(final, 'CSeq') == ['2 REGISTER']
    report.setdefault('checks', []).append('The registrar verified a challenged REGISTER through the proxy using SHA-256 Digest and qop=auth')
    report['sip_register_challenge'] = dict(statuses=[401, 200], cseq=[1, 2], algorithm='SHA-256',
                                            qop='auth', same_call_id=True, registrar_validated_digest=True)
