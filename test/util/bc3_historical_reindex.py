#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Reindex public raw block files in a fresh, isolated task-owned node.

Use only an explicitly supplied offline block export. No source index, config,
wallet, cookie, or chainstate is copied. All RPC is to the newly started node;
network activity is disabled and the only listener is loopback RPC.
"""
import argparse
import base64
import hashlib
import http.client
import ipaddress
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import time


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def check_sockets(pid, rpc_port):
    inodes = set()
    for fd in Path(f'/proc/{pid}/fd').iterdir():
        try:
            target = os.readlink(fd)
        except FileNotFoundError:
            continue
        if target.startswith('socket:['):
            inodes.add(target[8:-1])
    result = []
    for protocol in ['tcp', 'tcp6', 'udp', 'udp6']:
        for line in Path(f'/proc/{pid}/net/{protocol}').read_text().splitlines()[1:]:
            fields = line.split()
            if fields[9] not in inodes:
                continue
            endpoints = []
            for encoded in fields[1:3]:
                host, port = encoded.split(':')
                raw = bytes.fromhex(host)
                raw = b''.join(raw[index:index + 4][::-1] for index in range(0, len(raw), 4))
                address, port = ipaddress.ip_address(raw), int(port, 16)
                if port and not address.is_loopback:
                    raise RuntimeError('Nonloopback socket in test node')
                if port in (38337, 38338):
                    raise RuntimeError('Protected endpoint in test node')
                endpoints.append((str(address), port))
            if fields[3] == '0A' and endpoints[0] != ('127.0.0.1', rpc_port):
                raise RuntimeError('Unexpected test listener')
            if fields[3] == '01' and endpoints[0][1] != rpc_port:
                raise RuntimeError('Unexpected outbound test connection')
            result.append({'protocol': protocol, 'state': fields[3], 'local': endpoints[0], 'remote': endpoints[1]})
    return result


def audit_headers(corpus, expected):
    assert corpus.stat().st_size == expected['headers'] * 80
    assert digest(corpus) == expected['header_corpus_sha256']
    previous = bytes(32)
    bit11 = []
    sha3_blocks = 0
    with corpus.open('rb') as stream:
        for height in range(expected['headers']):
            header = stream.read(80)
            assert header[4:36] == previous, height
            version = int.from_bytes(header[:4], 'little')
            assert bool(version & 0x1000) == (height >= 30240), height
            if version & 0x800:
                bit11.append(height)
            if version & 0x1000:
                previous = header
                for _ in range(3):
                    previous = hashlib.sha3_256(previous).digest()
                sha3_blocks += 1
            else:
                previous = hashlib.sha256(hashlib.sha256(header).digest()).digest()
            if height == 30240:
                assert int.from_bytes(header[72:76], 'little') == 0x1d00ffff
                assert previous[::-1].hex() == '000000007c535e87764888eaf5d38359e2ba731a9fc075d01448cd90616575ab'
    assert not bit11
    assert previous[::-1].hex() == expected['pinned_tip']
    return {'headers': expected['headers'], 'height': expected['pinned_height'],
            'tip': expected['pinned_tip'], 'sha3_headers': sha3_blocks,
            'bit11_heights': bit11, 'corpus_sha256': expected['header_corpus_sha256'],
            'original_observation_utc': expected['observed_utc'], 'fresh_live_tip': False}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--binary', type=Path, required=True)
    parser.add_argument('--blocks-dir', type=Path, required=True)
    parser.add_argument('--headers', type=Path, required=True)
    parser.add_argument('--metadata', type=Path, required=True)
    parser.add_argument('--scratch', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    parser.add_argument('--rpc-port', type=int, default=39791)
    args = parser.parse_args()
    if not 1024 <= args.rpc_port <= 65535 or args.rpc_port in (38337, 38338):
        parser.error('RPC port must be an unreserved nonprivileged port')
    os.umask(0o077)
    data = args.scratch.resolve() / 'historical-node'
    data.mkdir(parents=True, exist_ok=False)
    blocks = data / 'blocks'
    blocks.mkdir()
    expected = json.loads(args.metadata.read_text(encoding='ascii'))
    report = {'independent_header_audit': audit_headers(args.headers, expected), 'source_files': [], 'runs': []}
    source = args.blocks_dir.resolve()
    inputs = sorted(source.glob('blk[0-9][0-9][0-9][0-9][0-9].dat'))
    if (source / 'xor.dat').exists():
        inputs.append(source / 'xor.dat')
    if not inputs:
        raise RuntimeError('No public raw block files supplied')
    for original in inputs:
        if original.is_symlink() or not original.is_file():
            raise RuntimeError('Raw block export must contain ordinary files')
        target = blocks / original.name
        shutil.copyfile(original, target)
        original_hash = digest(original)
        assert digest(target) == original_hash
        report['source_files'].append({'name': original.name, 'bytes': original.stat().st_size, 'sha256': original_hash})
    config = data / 'bitcoinIII.conf'
    config.write_text(f'''server=1
listen=0
networkactive=0
connect=0
rpcport={args.rpc_port}
rpcbind=127.0.0.1:{args.rpc_port}
rpcallowip=127.0.0.1
dnsseed=0
fixedseeds=0
dns=0
discover=0
listenonion=0
natpmp=0
onion=0
blocksonly=1
disablewallet=1
assumevalid=0
dbcache=256
maxmempool=50
par=2
logips=0
''', encoding='ascii')

    def rpc(method, *params, timeout=60):
        authorization = base64.b64encode((data / '.cookie').read_bytes().strip()).decode('ascii')
        connection = http.client.HTTPConnection('127.0.0.1', args.rpc_port, timeout=timeout)
        try:
            connection.request('POST', '/', json.dumps({'jsonrpc': '2.0', 'id': 1, 'method': method, 'params': list(params)}),
                               {'Authorization': 'Basic ' + authorization, 'Content-Type': 'application/json'})
            response = connection.getresponse()
            body = json.loads(response.read(8 * 1024 * 1024))
            if body.get('error'):
                raise RuntimeError('Test node RPC error code ' + str(body['error']['code']))
            return body['result']
        finally:
            connection.close()

    for mode in ['-reindex', '-reindex-chainstate']:
        with socket.socket() as probe:
            probe.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            probe.bind(('127.0.0.1', args.rpc_port))
        command = [str(args.binary.resolve()), '-datadir=' + str(data), '-conf=' + str(config),
                   '-nosettings', '-printtoconsole=0', mode]
        started = time.monotonic()
        with (data / (mode[1:] + '.process.log')).open('w', encoding='ascii') as output:
            process = subprocess.Popen(command, stdout=output, stderr=subprocess.STDOUT)
            try:
                previous_height = -1
                while time.monotonic() - started < 1200:
                    if process.poll() is not None:
                        raise RuntimeError('Test node exited during reindex')
                    topology = check_sockets(process.pid, args.rpc_port)
                    try:
                        info = rpc('getblockchaininfo')
                    except (FileNotFoundError, ConnectionError, RuntimeError):
                        time.sleep(0.5)
                        continue
                    assert rpc('getpeerinfo') == []
                    assert rpc('getnetworkinfo')['networkactive'] is False
                    if info['blocks'] // 10000 != previous_height // 10000:
                        print(mode, 'height', info['blocks'], flush=True)
                        previous_height = info['blocks']
                    if info['blocks'] >= expected['pinned_height']:
                        break
                    time.sleep(1)
                else:
                    raise RuntimeError('Historical replay timed out')
                assert rpc('getblockhash', expected['pinned_height']) == expected['pinned_tip']
                assert rpc('verifychain', 4, 0, timeout=600)
                report['runs'].append({'mode': mode, 'height': info['blocks'], 'pinned_tip_matches': True,
                                       'verifychain_level4_all_blocks': True, 'no_peers': True,
                                       'networkactive': False, 'seconds': time.monotonic() - started,
                                       'sockets': topology})
                args.report.write_text(json.dumps(report, indent=2) + '\n', encoding='ascii')
                print(mode, 'PASS', info['blocks'], flush=True)
            finally:
                if process.poll() is None:
                    try:
                        rpc('stop')
                        process.wait(timeout=60)
                    except Exception:
                        process.terminate()
                        try:
                            process.wait(timeout=10)
                        except subprocess.TimeoutExpired:
                            process.kill()
                            process.wait()
    assert all(digest(source / item['name']) == item['sha256'] for item in report['source_files'])
    report['source_files_unchanged'] = True
    args.report.write_text(json.dumps(report, indent=2) + '\n', encoding='ascii')


if __name__ == '__main__':
    main()
