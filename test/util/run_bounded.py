#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Run a reviewed Linux test command with task-only limits and cleanup.

Example:
  python3 test/util/run_bounded.py --scratch=/tmp/bc3-owned-test -- \
    python3 build/test/functional/feature_bc3_fork.py --tmpdir={scratch}/nodes

The scratch directory must not exist. {scratch} in arguments is replaced with
its absolute path. Only children in the new process group are terminated.
CPU affinity and inherited rlimits are kernel-enforced; aggregate RSS, file
descriptors and allocated scratch disk are sampled, so those thresholds are
stop conditions, not hard cgroup quotas. This is not a network sandbox: review
commands and verify their topology before any load. No existing service or
host networking/resource configuration is modified.
"""
import argparse
import json
import os
from pathlib import Path
import resource
import shutil
import signal
import subprocess
import sys
import time


def process_stats(pid):
    """Read only a known task PID. Return its identity and resource counters."""
    try:
        fields = Path(f"/proc/{pid}/stat").read_text().split(") ", 1)[1].split()
        children = set()
        for task in Path(f"/proc/{pid}/task").iterdir():
            try:
                children.update(map(int, (task / "children").read_text().split()))
            except (FileNotFoundError, ProcessLookupError):
                pass
        try:
            fds = len(list(Path(f"/proc/{pid}/fd").iterdir()))
        except PermissionError:
            # Exec/exit can briefly restrict fd metadata before the process
            # becomes a zombie. The readable status table gives a conservative
            # descriptor-capacity bound during that race.
            status = Path(f"/proc/{pid}/status").read_text().splitlines()
            fds = next((int(line.split()[1]) for line in status if line.startswith("FDSize:")), 0)
        return {
            "start": int(fields[19]), "pgrp": int(fields[2]),
            "cpu": (int(fields[11]) + int(fields[12])) / os.sysconf("SC_CLK_TCK"),
            "rss": int(fields[21]) * os.sysconf("SC_PAGE_SIZE"),
            "fds": fds, "children": children,
        }
    except (FileNotFoundError, ProcessLookupError):
        return None


def disk_bytes(directory):
    total = 0
    for parent, _, names in os.walk(directory, followlinks=False):
        for name in names:
            try:
                total += (Path(parent) / name).lstat().st_blocks * 512
            except FileNotFoundError:
                pass
    return total


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--scratch", type=Path, required=True)
    parser.add_argument("--seconds", type=int, default=1800)
    parser.add_argument("--cpus", type=int, default=2)
    parser.add_argument("--rss-mib", type=int, default=6144)
    parser.add_argument("--disk-mib", type=int, default=8192)
    parser.add_argument("--address-mib", type=int, default=4096)
    parser.add_argument("--cpu-seconds", type=int, default=600)
    parser.add_argument("--file-mib", type=int, default=256)
    parser.add_argument("--min-free-mib", type=int, default=10240)
    parser.add_argument("--aggregate-fds", type=int, default=4096)
    parser.add_argument("--processes", type=int, default=128)
    parser.add_argument("--capture-output", action="store_true",
                        help="write child stdout/stderr to scratch/command.log")
    parser.add_argument("command", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    command = args.command[1:] if args.command[:1] == ["--"] else args.command
    if not command or sys.platform != "linux":
        parser.error("a reviewed command and Linux are required")
    for name, value in vars(args).items():
        if isinstance(value, int) and not isinstance(value, bool) and value <= 0:
            parser.error(f"{name} must be positive")
    scratch = args.scratch.absolute()
    if scratch.exists() or scratch.is_symlink():
        parser.error("scratch must be a fresh, nonexistent directory")
    scratch.mkdir(mode=0o700)
    scratch = scratch.resolve()
    if shutil.disk_usage(scratch).free < args.min_free_mib << 20:
        parser.error("insufficient free disk headroom")
    # The cache prefix is exclusive to this run, avoiding inherited .pyc files.
    cache = scratch / "pycache"
    cache.mkdir(mode=0o700)
    cpus = sorted(os.sched_getaffinity(0))[:args.cpus]
    if not cpus:
        parser.error("no available CPUs")
    ceilings = {
        resource.RLIMIT_AS: args.address_mib << 20,
        resource.RLIMIT_CPU: args.cpu_seconds,
        resource.RLIMIT_NOFILE: 1024,
        resource.RLIMIT_FSIZE: args.file_mib << 20,
        resource.RLIMIT_CORE: 0,
    }

    def child_limits():
        os.umask(0o077)
        os.sched_setaffinity(0, cpus)
        for kind, ceiling in ceilings.items():
            soft, hard = resource.getrlimit(kind)
            for existing in (soft, hard):
                if existing != resource.RLIM_INFINITY:
                    ceiling = min(ceiling, existing)
            resource.setrlimit(kind, (ceiling, ceiling))

    env = dict(os.environ, BC3_TEST_LOOPBACK_ONLY="1", BC3_TEST_SCRATCH=str(scratch),
               PYTHONPYCACHEPREFIX=str(cache), TMPDIR=str(scratch))
    command = [part.replace("{scratch}", str(scratch)) for part in command]
    started = time.monotonic()
    report = {"limits": {key: value for key, value in vars(args).items() if key not in {"scratch", "command"}},
              "cpu_affinity": cpus, "aggregate_limits": "sampled stop thresholds; not cgroup quotas",
              "peak_rss_bytes": 0, "peak_disk_bytes": 0, "peak_fds": 0, "peak_processes": 0}
    output = (scratch / "command.log").open("w", encoding="utf8") if args.capture_output else None
    proc = subprocess.Popen(command, env=env, start_new_session=True, preexec_fn=child_limits,
                            stdout=output, stderr=subprocess.STDOUT if output is not None else None)
    identities, cpu_totals, known = {}, {}, {proc.pid}
    interrupted = []
    for signum in (signal.SIGINT, signal.SIGTERM):
        signal.signal(signum, lambda signum, frame: interrupted.append(signum))

    def sample():
        live, todo, visited = {}, list(known), set()
        while todo:
            pid = todo.pop()
            if pid in visited:
                continue
            visited.add(pid)
            data = process_stats(pid)
            if data is None:
                continue
            if pid in identities and identities[pid] != data["start"]:
                continue  # Never treat a reused PID as owned.
            if data["pgrp"] != proc.pid:
                raise RuntimeError("task child escaped the owned process group")
            identities[pid] = data["start"]
            known.add(pid)
            cpu_totals[pid] = max(cpu_totals.get(pid, 0), data["cpu"])
            live[pid] = data
            todo.extend(data["children"])
        return live

    failure = None
    last_disk_check = -5.0
    try:
        while True:
            live = sample()
            elapsed = time.monotonic() - started
            rss, fds = sum(p["rss"] for p in live.values()), sum(p["fds"] for p in live.values())
            report["peak_rss_bytes"] = max(report["peak_rss_bytes"], rss)
            report["peak_fds"] = max(report["peak_fds"], fds)
            report["peak_processes"] = max(report["peak_processes"], len(live))
            if interrupted:
                failure = "interrupted"
            elif elapsed > args.seconds:
                failure = "wall time limit"
            elif rss > args.rss_mib << 20:
                failure = "aggregate RSS limit"
            elif fds > args.aggregate_fds or len(live) > args.processes:
                failure = "aggregate process/file descriptor limit"
            if elapsed - last_disk_check >= 5 or proc.poll() is not None:
                allocated = disk_bytes(scratch)
                report["peak_disk_bytes"] = max(report["peak_disk_bytes"], allocated)
                if allocated > args.disk_mib << 20 or shutil.disk_usage(scratch).free < args.min_free_mib << 20:
                    failure = "scratch disk or free-space limit"
                last_disk_check = elapsed
            if failure or proc.poll() is not None:
                break
            time.sleep(0.2)
    except Exception as exc:
        failure = type(exc).__name__ + ": " + str(exc)
    finally:
        # Cleanup addresses only the process group created by this invocation.
        try:
            os.killpg(proc.pid, signal.SIGTERM)
        except ProcessLookupError:
            pass
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            proc.poll()
            remaining = []
            for pid, identity in identities.items():
                state = process_stats(pid)
                if state is not None and state["start"] == identity and state["rss"] > 0:
                    remaining.append(pid)
            if not remaining and proc.returncode is not None:
                break
            time.sleep(0.1)
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        proc.wait(timeout=10)
        if output is not None:
            output.close()
        report.update({"wall_seconds": time.monotonic() - started, "observed_cpu_seconds": sum(cpu_totals.values()),
                       "returncode": proc.returncode, "stop_reason": failure})
        (scratch / "resource-report.json").write_text(json.dumps(report, indent=2) + "\n")
    print("Bounded run: " + (failure or f"exit {proc.returncode}") +
          "; resource-report.json retained in scratch", flush=True)
    return 1 if failure else proc.returncode if proc.returncode >= 0 else 128 - proc.returncode


if __name__ == "__main__":
    sys.exit(main())
