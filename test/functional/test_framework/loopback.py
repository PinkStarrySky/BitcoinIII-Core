# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Opt-in safeguards for reviewed functional tests on a host with a live node.

This is a harness guard, not an operating-system network sandbox. Tests that
launch raw subprocesses or sockets still require review before execution.
"""
import ipaddress
import json
import os
from pathlib import Path
import unittest

RESERVED_PORTS = {38337, 38338}
_OWNED_PORTS = set()


def enabled():
    return os.environ.get("BC3_TEST_LOOPBACK_ONLY") == "1"


def check_port(port):
    try:
        number = int(port)
    except (TypeError, ValueError):
        raise RuntimeError("Isolated test requires a numeric port") from None
    if not 1 <= number <= 65535 or number in RESERVED_PORTS:
        raise RuntimeError("Isolated test attempted an invalid or reserved permanent-node port")


def check_address(host, port=None):
    try:
        # Zone identifiers can route through an interface and are unnecessary
        # for loopback. Hostnames must never trigger a DNS lookup.
        address = ipaddress.ip_address(host) if "%" not in host else None
    except ValueError:
        address = None
    if address is None or not address.is_loopback:
        raise RuntimeError("Isolated test requires a numeric loopback address")
    if port is not None:
        check_port(port)


def register_port(port):
    """Register a listener allocated to a disposable TestNode or local peer."""
    check_port(port)
    _OWNED_PORTS.add(int(port))


def check_owned_port(port):
    check_port(port)
    if int(port) not in _OWNED_PORTS:
        raise RuntimeError("Isolated connection target is not a registered disposable listener")


def check_endpoint(value, *, require_port=False, owned=False):
    if not isinstance(value, str):
        raise RuntimeError("Isolated test requires a numeric loopback endpoint")
    host, port = value, None
    if value.startswith("["):
        end = value.find("]")
        if end < 0:
            raise RuntimeError("Invalid bracketed loopback endpoint")
        host, tail = value[1:end], value[end + 1:]
        if tail:
            if not tail.startswith(":"):
                raise RuntimeError("Invalid loopback endpoint suffix")
            port = tail[1:]
    elif value.count(":") == 1:
        host, port = value.rsplit(":", 1)
    if require_port and port is None:
        raise RuntimeError("Isolated outgoing connection requires an explicit port")
    check_address(host, port)
    if owned:
        check_owned_port(port)


def _setting(text, *, config=False):
    text = text.strip()
    if config:
        text = text.split("#", 1)[0].strip()
        if not text or text.startswith("["):
            return None
    elif not text.startswith("-"):
        return None  # executable, or a valgrind option value
    key, sep, value = text.lstrip("-").partition("=")
    key, value = key.strip(), value.strip() if sep else "1"
    # Check network-qualified options even if the selected chain ignores them.
    key = key.rsplit(".", 1)[-1]
    if key.startswith("no"):
        key = key[2:]
        if value not in ("", "0", "1"):
            raise RuntimeError("Ambiguous negated option in isolated test")
        value = "1" if value == "0" else "0"
    return key, value


def validate_node_settings(args, config, *, datadir, chain_path):
    """Validate every source before process creation, returning normalized keys.

    Reject conflicting unsafe values even when a later safe override would win.
    Default settings.json is allowed only in the owned datadir and is checked
    too. Alternate configuration/settings sources are deliberately unsupported.
    """
    datadir, chain_path = Path(datadir).resolve(), Path(chain_path).resolve()
    owned_root = Path(os.environ.get("BC3_TEST_SCRATCH", datadir)).resolve()
    if not datadir.is_relative_to(owned_root):
        owned_root = datadir
    if not chain_path.is_relative_to(datadir):
        raise RuntimeError("Isolated chain directory escapes the owned datadir")
    settings = [entry for arg in args if (entry := _setting(arg)) is not None]
    settings += [entry for line in config.splitlines() if (entry := _setting(line, config=True)) is not None]
    settings_path = chain_path / "settings.json"
    if settings_path.is_symlink():
        raise RuntimeError("Isolated test refuses a symlinked settings file")
    if settings_path.exists() and not any(key == "settings" and value == "0" for key, value in settings):
        try:
            stored = json.loads(settings_path.read_text(encoding="utf8"))
        except (OSError, ValueError):
            raise RuntimeError("Isolated test cannot validate settings.json") from None
        if not isinstance(stored, dict):
            raise RuntimeError("Isolated settings.json must contain an object")
        for key, values in stored.items():
            for value in values if isinstance(values, list) else [values]:
                if isinstance(value, bool):
                    value = "1" if value else "0"
                settings.append(_setting(f"-{key}={value}"))
    for key, value in settings:
        if key in {"conf", "includeconf"} or key == "settings" and value != "0":
            raise RuntimeError("Isolated test forbids alternate or included configuration/settings")
        if key == "datadir" and Path(value).resolve() != datadir:
            raise RuntimeError("Isolated test attempted to replace its owned datadir")
        if key in {"blocknotify", "walletnotify", "alertnotify", "startupnotify", "signer"}:
            raise RuntimeError("Isolated test forbids unreviewed external command hooks")
        if key in {"blocksdir", "walletdir", "rpccookiefile", "debuglogfile", "pid"}:
            location = Path(value)
            if not location.is_absolute():
                location = chain_path / location
            if not location.resolve().is_relative_to(owned_root):
                raise RuntimeError("Isolated node output escapes its owned scratch directory")
        if key in {"dns", "dnsseed", "fixedseeds", "discover", "listenonion", "natpmp", "upnp",
                   "proxy", "onion", "i2psam", "i2pacceptincoming", "daemon", "daemonwait"} and value != "0":
            raise RuntimeError("Isolated test forbids discovery, routing, or daemonization: " + key)
        if key in {"port", "rpcport"}:
            check_port(value)
        if key in {"bind", "whitebind", "rpcbind", "connect", "addnode", "seednode", "externalip"}:
            if key == "connect" and value == "0":
                continue
            endpoint = value.rsplit("@", 1)[-1] if key == "whitebind" else value
            if key == "bind":
                endpoint = endpoint.split("=", 1)[0]
            outgoing = key in {"connect", "addnode", "seednode"}
            check_endpoint(endpoint, require_port=outgoing, owned=outgoing)
        if key == "rpcallowip":
            try:
                network = ipaddress.ip_network(value, strict=False)
            except ValueError:
                raise RuntimeError("Invalid isolated RPC allowlist") from None
            if not network.network_address.is_loopback or not network.broadcast_address.is_loopback:
                raise RuntimeError("Isolated RPC allowlist must contain only loopback")
        if key.startswith("zmqpub") and not key.endswith("hwm"):
            if value.startswith("tcp://"):
                check_endpoint(value[6:], require_port=True)
            elif value.startswith("unix:"):
                if not Path(value[5:]).resolve().is_relative_to(owned_root):
                    raise RuntimeError("Isolated ZMQ socket must be inside its owned scratch directory")
            else:
                raise RuntimeError("Isolated test requires a loopback TCP or owned Unix ZMQ endpoint")
    return {key for key, _ in settings}


def inspect_sockets(pid):
    """Verify Linux TCP sockets belonging only to an owned child process."""
    inodes = set()
    for fd in Path(f"/proc/{pid}/fd").iterdir():
        try:
            target = os.readlink(fd)
        except FileNotFoundError:
            continue
        if target.startswith("socket:["):
            inodes.add(target[8:-1])
    sockets = []
    for protocol in ("tcp", "tcp6"):
        for line in Path(f"/proc/{pid}/net/{protocol}").read_text().splitlines()[1:]:
            fields = line.split()
            if fields[9] not in inodes:
                continue
            endpoints = []
            for encoded in fields[1:3]:
                host, port = encoded.split(":")
                raw = bytes.fromhex(host)
                raw = b"".join(raw[i:i + 4][::-1] for i in range(0, len(raw), 4))
                endpoints.append((str(ipaddress.ip_address(raw)), int(port, 16)))
            check_address(*endpoints[0])
            if fields[3] != "0A":  # A listening socket has an unspecified remote endpoint.
                check_address(*endpoints[1])
            sockets.append({"local": endpoints[0], "remote": None if fields[3] == "0A" else endpoints[1],
                            "listening": fields[3] == "0A"})
    if not sockets:
        raise RuntimeError("No owned TCP sockets found during isolated node startup")
    return sockets


class TestLoopbackGuard(unittest.TestCase):
    def validate(self, *args, config=""):
        return validate_node_settings(args, config, datadir="/tmp/guard-unit-owned", chain_path="/tmp/guard-unit-owned/regtest")

    def test_accepts_explicit_loopback(self):
        register_port(19446)
        self.validate("-bind=127.0.0.1:19444", "-rpcbind=[::1]:19445", "-rpcallowip=127.0.0.0/8",
                      "-connect=127.0.0.2:19446", "-noconnect", "-nodns", "-nosettings",
                      config="[regtest]\n  bind = 127.0.0.1:19444 # local\n")

    def test_rejects_bypasses(self):
        cases = ["-conf=/tmp/other", "-includeconf=extra.conf", "-settings=/tmp/other", "-datadir=/tmp/other",
                 "-bind=0.0.0.0:19444", "-bind=[::]:19444", "-rpcbind=192.168.0.1", "-bind=localhost",
                 "-connect=127.0.0.1", "-connect=127.0.0.1:038338", "-rpcport=038337",
                 "-rpcallowip=0.0.0.0/0", "-regtest.bind=1.2.3.4", "-noproxy=0", "-dns", "-daemon",
                 "-zmqpubhashblock=tcp://*:19446", "-zmqpubrawblock=tcp://127.0.0.1:38338",
                 "-zmqpubrawblock=unix:/tmp/outside.sock", "-bind=[::1%lo]:19444",
                 "-blocknotify=some-command", "-walletdir=/tmp/outside", "-pid=../../elsewhere"]
        for setting in cases:
            with self.subTest(setting=setting), self.assertRaises(RuntimeError):
                self.validate(setting)
            with self.subTest(config=setting), self.assertRaises(RuntimeError):
                self.validate(config="  " + setting.lstrip("-").replace("=", " = ", 1) + "  # ignored comment")

    def test_validates_private_persistent_settings(self):
        import tempfile
        with tempfile.TemporaryDirectory() as temp:
            chain = Path(temp) / "regtest"
            chain.mkdir()
            settings = chain / "settings.json"
            settings.write_text('{"wallet":["disposable"],"proxy":"127.0.0.1:1234"}')
            with self.assertRaises(RuntimeError):
                validate_node_settings([], "", datadir=temp, chain_path=chain)
            settings.write_text('{"wallet":["disposable"],"connect":["127.0.0.1:19446"]}')
            register_port(19446)
            validate_node_settings([], "", datadir=temp, chain_path=chain)
            settings.write_text('{"nodnsseed":false}')
            with self.assertRaises(RuntimeError):
                validate_node_settings([], "", datadir=temp, chain_path=chain)

    def test_requires_registered_peer(self):
        with self.assertRaises(RuntimeError):
            check_endpoint("127.0.0.1:19447", require_port=True, owned=True)
        register_port(19447)
        check_endpoint("127.0.0.1:19447", require_port=True, owned=True)
        with self.assertRaises(RuntimeError):
            check_endpoint("192.168.0.1:19447", require_port=True, owned=True)


if __name__ == "__main__":
    unittest.main()
