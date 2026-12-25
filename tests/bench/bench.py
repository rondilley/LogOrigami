#!/usr/bin/env python3
"""Compares logami with zstd, xz, and gzip on the test corpus.

usage: bench.py [--logami PATH] [--levels 3,9] [--gate] [FILE or DIR ...]
       (default: samples/private and samples/public)

Size:  all files and tools, in parallel. Each result is decompressed and compared with the source.
Speed: only the fast tools, one at a time on one core. The value is the median of --runs runs.
       It is source bytes divided by CPU time (user + system), with the file in the page cache.
       --all-speed also measures the slow tools.
Memory: the largest resident memory of the tool, from GNU time. (The value from wait4 is not
       correct here: it includes the memory of this Python program.)
Each tool uses one thread. zstd 1.5.7 and xz 5.6 use more threads by default.

Exit code: 0 = correct. 1 = a tool failed, a result was not the same as the source, or --gate failed.
--gate: logami (highest level) must be smaller than zstd -19 and xz -6 for each file larger than 1 MB.
"""
import argparse
import hashlib
import json
import os
import signal
import statistics
import subprocess
import sys
import tempfile
import threading
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TIMEOUT = 600
GNU_TIME = "/usr/bin/time"


class ToolError(Exception):
    pass


def tools(logami, levels):
    """Name -> (compress command, decompress command, measure the speed)."""
    t = {
        "gzip -6": (["gzip", "-6", "-c"], ["gzip", "-dc"], False),
        "zstd -3": (["zstd", "-q", "-3", "--single-thread", "-c"], ["zstd", "-q", "-dc"], True),
        "zstd -19": (["zstd", "-q", "-19", "--single-thread", "-c"], ["zstd", "-q", "-dc"], False),
        "xz -6": (["xz", "-6", "-T1", "-c"], ["xz", "-T1", "-dc"], False),
    }
    for n in levels if logami else []:
        t[f"logami -{n}"] = ([logami, f"-{n}", "-T", "1", "-c"], [logami, "-d", "-T", "1", "-c"], True)
    return t


def run(cmd, src, dst):
    """Runs cmd with src as stdin and dst as stdout. Returns (CPU seconds, peak memory in KB)."""
    try:
        with open(src, "rb") as i, open(dst, "wb") as o, tempfile.TemporaryFile() as err, \
                tempfile.NamedTemporaryFile("r") as mem:
            p = subprocess.Popen([GNU_TIME, "-q", "-f", "%M", "-o", mem.name] + cmd,
                                 stdin=i, stdout=o, stderr=err, start_new_session=True)
            killer = threading.Timer(TIMEOUT, os.killpg, (p.pid, signal.SIGKILL))
            killer.start()
            _, status, usage = os.wait4(p.pid, 0)
            too_slow = not killer.is_alive()
            killer.cancel()
            p.returncode = os.waitstatus_to_exitcode(status)
            if p.returncode != 0:
                err.seek(0)
                why = "too slow" if too_slow else err.read(300).decode(errors="replace").strip()
                raise ToolError(f"{' '.join(cmd)}: exit {p.returncode}: {why}")
            return usage.ru_utime + usage.ru_stime, int(mem.read())
    except (OSError, ValueError) as e:
        raise ToolError(f"{' '.join(cmd)}: {e}") from e


def digest(path):
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").digest()


def size_job(name, tool, src, tmp):
    """Returns (name, src, (packed size, compress KB, decompress KB) or None, error or None)."""
    c, d, _ = tool
    with tempfile.TemporaryDirectory(dir=tmp) as w:
        packed, back = Path(w, "packed"), Path(w, "back")
        try:
            _, cm = run(c, src, packed)
            _, dm = run(d, packed, back)
        except ToolError as e:
            return name, src, None, str(e)
        if digest(src) != digest(back):
            return name, src, None, "the decompressed file is NOT the same as the source"
        return name, src, (packed.stat().st_size, cm, dm), None


def speed_job(tool, src, tmp, runs):
    """Returns the median CPU seconds to compress and to decompress."""
    c, d, _ = tool
    with tempfile.TemporaryDirectory(dir=tmp) as w:
        packed, back = Path(w, "packed"), Path(w, "back")
        ct = [run(c, src, packed)[0] for _ in range(runs)]
        dt = [run(d, packed, back)[0] for _ in range(runs)]
    return max(statistics.median(ct), 1e-3), max(statistics.median(dt), 1e-3)


def table(head, rows):
    w = [max(len(str(r[i])) for r in [head] + rows) for i in range(len(head))]
    for k, r in enumerate([head] + rows):
        print("  ".join(str(x).ljust(w[i]) if i == 0 else str(x).rjust(w[i]) for i, x in enumerate(r)))
        if k == 0:
            print("  ".join("-" * x for x in w))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("paths", nargs="*", type=Path, default=[ROOT / "samples/private", ROOT / "samples/public"])
    ap.add_argument("--logami", help="the logami program")
    ap.add_argument("--levels", default="3,9", help="logami levels (default 3,9)")
    ap.add_argument("--gate", action="store_true", help="fail if logami is not the smallest")
    ap.add_argument("--no-speed", action="store_true", help="measure the size only")
    ap.add_argument("--all-speed", action="store_true", help="also measure the speed of the slow tools")
    ap.add_argument("--runs", type=int, default=3)
    ap.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) // 4))
    ap.add_argument("--json", type=Path, help="also write the results to this file")
    a = ap.parse_args()
    if a.gate and not a.logami:
        ap.error("--gate needs --logami")
    files = []
    for p in a.paths:
        files += sorted(p.glob("*.log")) if p.is_dir() else [p]
    if not os.access(GNU_TIME, os.X_OK):
        ap.error(f"{GNU_TIME} (GNU time) is necessary for the memory measurement")
    missing = [str(f) for f in files if not f.is_file()]
    if missing or not files:
        ap.error("no such file: " + ", ".join(missing or [str(p) for p in a.paths]))
    levels = sorted(int(x) for x in a.levels.split(","))
    logami = os.path.abspath(a.logami) if a.logami else None
    ts, errors, size, mem = tools(logami, levels), [], {}, {}

    with tempfile.TemporaryDirectory(prefix="logami-bench-") as tmp:
        jobs = sorted(((n, t, f, tmp) for f in files for n, t in ts.items()), key=lambda j: -j[2].stat().st_size)
        with ThreadPoolExecutor(a.jobs) as ex:
            for name, src, res, err in ex.map(lambda j: size_job(*j), jobs):
                size[src, name] = res and res[0]
                mem[src, name] = res and res[1:]
                if err:
                    errors.append(f"{src.name}: {name}: {err}")
        speed = {}
        for name, t in ts.items():
            if a.no_speed or not (t[2] or a.all_speed):
                continue
            for f in files:
                if size[f, name] is not None and f.stat().st_size >= 1_000_000:
                    try:
                        speed[f, name] = speed_job(t, f, tmp, a.runs)
                    except ToolError as e:
                        errors.append(f"{f.name}: {name}: {e}")

    names = list(ts)
    print("How many times smaller the file became (a larger number is better)\n")
    rows = []
    for f in files:
        raw = f.stat().st_size
        rows.append([f.stem, f"{raw / 1e6:.1f}"] +
                    ["FAIL" if size[f, n] is None else f"{raw / size[f, n]:.1f}" if size[f, n] else "-" for n in names])
    table(["log", "MB"] + names, rows)
    timed = [n for n in names if any(k[1] == n for k in speed)]
    if timed:
        print("\nSpeed on one core, in MB of source per second of CPU time\n")
        rows = [[f.stem] + [f"{f.stat().st_size / 1e6 / speed[f, n][k]:.0f}" if (f, n) in speed else "-" for n in timed for k in (0, 1)]
                for f in files if any((f, n) in speed for n in timed)]
        table(["log"] + [f"{n} {w}" for n in timed for w in ("compress", "decompress")], rows)

    print("\nSummary of each tool, for the files above\n")
    rows = []
    for n in names:
        ok = [f for f in files if size[f, n] is not None]
        sp = [f for f in files if (f, n) in speed]
        mb = sum(f.stat().st_size for f in sp) / 1e6
        rows.append([n, f"{sum(f.stat().st_size for f in ok) / sum(size[f, n] for f in ok):.1f}" if ok else "FAIL"] +
                    [f"{mb / sum(speed[f, n][k] for f in sp):.0f}" if sp else "-" for k in (0, 1)] +
                    [f"{max(mem[f, n][k] for f in ok) / 1024:.0f}" if ok else "-" for k in (0, 1)])
    table(["tool", "times smaller", "compress MB/s", "decompress MB/s",
           "compress memory MB", "decompress memory MB"], rows)

    if a.gate:
        best = f"logami -{levels[-1]}"
        for f in files:
            if f.stat().st_size > 1_000_000 and size[f, best] is not None:
                for other in ("zstd -19", "xz -6"):
                    if size[f, other] is not None and size[f, best] >= size[f, other]:
                        errors.append(f"{f.name}: GATE: {best} ({size[f, best]}) is not smaller than {other} ({size[f, other]})")
    if a.json:
        try:
            a.json.parent.mkdir(parents=True, exist_ok=True)
            a.json.write_text(json.dumps([{
                "file": f.name, "raw": f.stat().st_size, "tool": n, "size": size[f, n],
                "compress_cpu_s": speed.get((f, n), (None, None))[0],
                "decompress_cpu_s": speed.get((f, n), (None, None))[1],
                "compress_peak_kb": (mem[f, n] or (None, None))[0],
                "decompress_peak_kb": (mem[f, n] or (None, None))[1]} for f in files for n in names], indent=1) + "\n")
        except OSError as e:
            errors.append(f"cannot write {a.json}: {e}")
    print(f"\n{len(files)} files, {len(names)} tools, {len(errors)} errors")
    for e in errors:
        print("ERROR: " + e)
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
