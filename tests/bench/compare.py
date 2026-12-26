#!/usr/bin/env python3
"""Compares logami with other template compressors: DeLog, Denum, LogLite, CLP. Also zstd and xz.

usage: compare.py DIR size|speed [--logami PATH] [--logs A,B] [--tools A,B]     (DIR is from compare_setup.sh)

size:  all logs, five jobs at the same time. Each result is decompressed and compared with the source.
speed: one job at a time, three rounds, only the logs of NEW and UNSEEN. Median of each log.
       The time is elapsed time with four threads. CLP and LogLite use one thread.
The other programs run without a network, and can write only to their own directory. Results: DIR/MODE.json
"""
import argparse, json, math, os, shutil, statistics, subprocess, time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
NEW = ["Proxifier", "Zookeeper", "Mac", "HealthApp", "HPC", "OpenStack", "Hadoop", "BGL"]
UNSEEN = ["HDFS", "HDFS2", "Spark", "Thunderbird", "Windows", "Android"]      # no change of logami came from these
TOOLS = ["logami -3", "logami -9", "DeLog", "DeLog-L", "DeLog, no rules", "Denum", "LogLite + xz", "CLP -3", "CLP -19", "zstd -19", "xz -9"]


def run(cmd, d, out=None):
    """Runs cmd in a sandbox. Returns (elapsed seconds, peak MB)."""
    box = ["bwrap", "--ro-bind", "/", "/", "--dev", "/dev", "--proc", "/proc", "--bind", d, d, "--unshare-net", "--die-with-parent", "--chdir", d]
    mem = d / "mem"
    with open(out or d / "stdout", "wb") as o, open(d / "stderr", "wb") as e:
        t = time.perf_counter()
        p = subprocess.run([str(c) for c in box + ["/usr/bin/time", "-q", "-f", "%M", "-o", mem] + cmd],
                           stdin=subprocess.DEVNULL, stdout=o, stderr=e, timeout=600, env=dict(os.environ, TMPDIR=str(d)))
        t = time.perf_counter() - t
    if p.returncode:
        raise RuntimeError(f"exit {p.returncode}: " + (d / "stderr").read_text(errors="replace")[-200:])
    return t, int(mem.read_text()) / 1024


def size(d):
    return sum(f.stat().st_size for f in Path(d).rglob("*") if f.is_file())


def job(base, logami, tool, name):
    log = (base / "logs" / f"{name}.log").resolve()
    d, b = base / "jobs" / f"{tool}.{name}".replace(" ", "_"), base / "bin"
    shutil.rmtree(d, ignore_errors=True)
    d.mkdir(parents=True)
    z, back = d / "z", d / "back"
    r = {"tool": tool, "log": name, "raw": log.stat().st_size, "same": False}
    try:
        if tool.split()[0] in ("logami", "zstd", "xz"):
            c, x = {"logami": ([logami, tool.split()[1], "-T", 4, "-c", log], [logami, "-T", 4, "-dc", z]),
                    "zstd": (["zstd", "-q", "-19", "-T4", "-c", log], ["zstd", "-q", "-dc", z]),
                    "xz": (["xz", "-9", "-T4", "-c", log], ["xz", "-T4", "-dc", z])}[tool.split()[0]]
            r["c"], r["size"] = run(c, d, z), z.stat().st_size
            r["d"] = run(x, d, back)
        elif tool.startswith("DeLog"):                      # the name of the log selects regular expressions in the program
            n = "unknown" if "no rules" in tool else name
            (d / "Logs" / n).mkdir(parents=True)
            (d / "Logs" / n / f"{n}.log").symlink_to(log)
            r["c"] = run([b / "delog", n, "text", 100000, 4, 0, "lzma", "fast" if tool == "DeLog-L" else "normal"], d)
            r["size"] = size(d / "output")
            r["d"] = run([b / "undelog", f"output/{n}", back, 4], d)
        elif tool == "Denum":
            (d / "a/b").mkdir(parents=True)
            (d / "Logs" / name).mkdir(parents=True)
            (d / "Logs" / name / f"{name}.log").symlink_to(log)
            r["c"] = run(["sh", "-c", f"cd a/b && exec '{b}/denum' {name} 100000 1 4"], d)
            r["size"] = size(d / "a/b/Baseline")
            r["d"] = run([b / "undenum", f"a/b/Baseline/Denum/results/{name}", back, 4], d)
        elif tool.startswith("LogLite"):
            c = run([b / "loglite", "--compress", "--file-path", log, "--com-output-path", z], d)
            e = run(["xz", "-9", "-T4", "-c", z], d, d / "z.xz")
            r["c"], r["size"] = (c[0] + e[0], max(c[1], e[1])), (d / "z.xz").stat().st_size
            e = run(["xz", "-T4", "-dc", d / "z.xz"], d, d / "z2")
            c = run([b / "loglite", "--decompress", "--file-path", d / "z2", "--decom-output-path", back], d)
            r["d"] = (c[0] + e[0], max(c[1], e[1]))
        elif tool.startswith("CLP"):
            clp = base / "clp/usr/bin/clp"
            r["c"] = run([clp, "c", "--compression-level", tool.split("-")[1], "--remove-path-prefix", log.parent, "arc", log], d)
            r["size"] = size(d / "arc")
            r["d"] = run([clp, "x", "arc", "out"], d)
            back = next(f for f in (d / "out").rglob("*") if f.is_file())
        r["same"] = subprocess.run(["cmp", "-s", log, back]).returncode == 0
    except Exception as e:
        r["error"] = str(e)
    shutil.rmtree(d)
    return r


def main():
    a = argparse.ArgumentParser(usage=__doc__.split("\n\n")[1])
    a.add_argument("dir", type=Path)
    a.add_argument("mode", choices=["size", "speed"])
    a.add_argument("--logami", type=Path, default=ROOT / "logami")
    a.add_argument("--logs")
    a.add_argument("--tools", help="separated by ;")
    o = a.parse_args()
    base, logami = o.dir.resolve(), o.logami.resolve()
    have = sorted(f.stem for f in (base / "logs").glob("*.log"))
    logs = o.logs.split(",") if o.logs else [n for n in UNSEEN + NEW if n in have] + ([n for n in have if n not in UNSEEN + NEW] if o.mode == "size" else [])
    tools = o.tools.split(";") if o.tools else [t for t in TOOLS if o.mode == "size" or t != "DeLog, no rules"]
    todo = [(base, logami, t, n) for n in logs for t in tools]
    if o.mode == "size":
        with ThreadPoolExecutor(5) as ex:
            res = list(ex.map(lambda j: job(*j), todo))
    else:                                                   # the slow tools run one time only
        res = [job(*j) for k in range(3) for j in todo if k == 0 or j[2] not in ("zstd -19", "xz -9", "CLP -19")]
    (base / f"{o.mode}.json").write_text(json.dumps(res))
    for r in res:
        if "error" in r or not r["same"]:
            print(f"NOT LOSSLESS: {r['tool']}, {r['log']} {r.get('error', '')}")
    if o.mode == "size":
        v = {(r["log"], r["tool"]): r["raw"] / r["size"] for r in res if "size" in r}
        print("| Log |", " | ".join(tools), "|")
        groups = [("mean, unseen logs", [n for n in logs if n in UNSEEN]), ("mean, new logs", [n for n in logs if n in NEW]), ("mean, development logs", [n for n in logs if n not in NEW + UNSEEN])]
        for n in logs:
            print(f"| {n} |", " | ".join(f"{v[n, t]:.1f}" if (n, t) in v else "-" for t in tools), "|")
        for g, m in groups:
            if m:
                print(f"| {g} |", " | ".join(f"{math.exp(sum(math.log(v[n, t]) for n in m) / len(m)):.1f}" if all((n, t) in v for n in m) else "-" for t in tools), "|")
    else:
        print("| Tool | Compress MB/s | Decompress MB/s | Compress memory MB | Decompress memory MB |")
        for t in tools:
            q = [r for r in res if r["tool"] == t and "d" in r]
            if {r["log"] for r in q} != set(logs):
                print(f"| {t} | - | - | - | - |")
                continue
            raw = sum({r["log"]: r["raw"] for r in q}.values()) / 1e6
            s = [raw / sum(statistics.median(r[k][0] for r in q if r["log"] == n) for n in logs) for k in "cd"]
            print(f"| {t} | {s[0]:.0f} | {s[1]:.0f} | {max(r['c'][1] for r in q):.0f} | {max(r['d'][1] for r in q):.0f} |")


if __name__ == "__main__":
    main()
