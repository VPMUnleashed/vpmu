"""Summarize a VPX Spike 2 run, in milliseconds. Defaults are JAWS switch numbers."""
import argparse
import csv
from collections import defaultdict
from math import ceil
from pathlib import Path
from statistics import median


def trace(path):
    data = path.read_text(encoding="utf-8-sig").splitlines()
    if not data or not data[-1].startswith("# dropped=0"):
        raise ValueError(f"{path}: missing footer or dropped events")
    meta = dict(item.split("=") for item in data.pop()[1:].split())
    return list(csv.DictReader(data)), meta


def rising(rows):
    levels = defaultdict(bool)
    for r in sorted(rows, key=lambda r: int(r["time_us"])):
        key = r["stage"], int(r["number"])
        high = bool(int(r["state"]))
        if levels[key] != high:
            levels[key] = high
            yield int(r["time_us"]), *key, high


def presses(rows, switches, origin="set"):
    """Match one chain per down. The next down closes the previous window.
    Keep late fires after release, but mark and limit them to 250 ms from down.
    Game-on is sampled at the press from the last observed notification.
    """
    active = {}
    result = []
    enabled = None
    for t, stage, number, high in rising(rows):
        if stage == "notify" and number == 33:
            enabled = high
        coil = switches.get(number) if stage in ("set", "read") else number
        if coil not in switches.values():
            continue
        if stage == origin:
            if high:
                active[coil] = dict(start=t, enabled=enabled, number=coil)
                result.append(active[coil])
            elif coil in active:
                active[coil]["up"] = t
        p = active.get(coil)
        if not p or not high or t - p["start"] > 250_000:
            continue
        if stage == "read" or (stage == "coil" and "read" in p) or (
                stage in ("mapped", "poll", "notify") and "coil" in p):
            p.setdefault(stage, t)
    return result


def stats(label, values):
    values = sorted(values)
    if not values:
        return
    n = len(values)
    print(f"{label:24} {n:5} {median(values):9.3f} {values[ceil(.95*n)-1]:9.3f} "
          f"{values[-1]:9.3f} {sum(v > 1000/60 for v in values):5}")


def videos(rows):
    # A new play/seek cancels any outstanding first frame on that pipeline.
    current = {}
    result = []
    for r in rows:
        pid, op = r["pipeline"], r["op"]
        if op in ("play", "seek", "replace", "open", "end"):
            current[pid] = {}
        p = current.setdefault(pid, {})
        if op == "picture":
            p.setdefault("fetch", int(r["host_us"]) / 1000)
            p.setdefault("picture", int(r["time_us"]))
        if op == "decoded":
            p["worker"] = int(r["host_us"]) / 1000
            p["queue"] = int(r["latency_us"]) / 1000
        if op == "first":
            p["first"] = int(r["latency_us"]) / 1000
            if "picture" in p:
                p["after fetch"] = (int(r["time_us"]) - p["picture"]) / 1000
            result.append(p)
            current[pid] = {}
    return result


def table_stats(path):
    if not path.exists():
        return
    pending = {}
    delays = []
    late = 0
    with path.open(newline="") as f:
        for r in csv.DictReader(f):
            n, ev, t = r["number"], r["event"], int(r["timer_ms"])
            if ev == "down":
                pending[n] = (t, False)
            elif n in pending and ev == "up":
                pending[n] = (pending[n][0], True)
            elif n in pending and ev == "fire":
                down, released = pending.pop(n)
                dt = (t - down) % 86400000
                if dt <= 250:
                    delays.append(dt)
                    late += released
    stats("script down -> fire", delays)
    print(f"Script fires after release: {late}")


def report(path, switches, window):
    edges, _ = trace(path / "edges.csv")
    video, meta = trace(path / "video.csv")
    epoch = int(meta["epoch_us"])
    starts = [int(r["time_us"]) + epoch for r in video if r["op"] in ("play", "replace", "seek")]
    origin = "set" if any(r["stage"] == "set" and int(r["number"]) in switches for r in edges) else "read"
    all_p = presses(edges, switches, origin)
    matched = [p for p in all_p if "coil" in p]
    live = [p for p in all_p if p["enabled"]]
    print(f"\n{path.name}: {len(all_p)} {origin} presses, {len(matched)} coils, "
          f"{len(live)} game-on presses ({sum('coil' not in p for p in live)} unmatched)")
    print(f"{'ms':24} {'n':>5} {'median':>9} {'p95':>9} {'max':>9} {'>16.7':>5}")
    def delta(a, b, ps=matched):
        return [(p[b]-p[a])/1000 for p in ps if a in p and b in p]
    for a, b in [("start", "read"), ("read", "coil"), ("start", "coil"),
                 ("coil", "mapped"), ("start", "mapped"), ("coil", "notify"), ("coil", "poll")]:
        if origin == "read" and a == "start" and b in ("read", "coil"):
            continue
        stats(f"{origin if a == 'start' else a} -> {b}", delta(a, b))
    for near in (True, False):
        group = [p for p in matched if any(abs(t-p["start"]) <= 1000*window for t in starts) == near]
        for stage in ("coil", "mapped"):
            stats(f"{'near' if near else 'far'} {origin} -> {stage}", delta("start", stage, group))
    # Only synchronous calls have an uninterrupted picture fetch. Summed
    # asynchronous polls and the retrospective worker events are not spans.
    spans = [(epoch + int(r["time_us"]) - int(r["host_us"]), epoch + int(r["time_us"]))
             for r in video if (r["op"] in ("seek", "replace", "retire", "open")
                                or (r["op"] == "picture" and r["async"] == "0"))
             and int(r["host_us"]) >= 1000]
    inside = [p for p in all_p if p["enabled"] and any(a <= p["start"] <= b for a, b in spans)]
    print(f"Game-on presses during >=1 ms video calls: {len(inside)}, "
          f"{sum('coil' not in p for p in inside)} unmatched")
    stats("overlap -> mapped", delta("start", "mapped", inside))
    table_stats(path / "table.csv")
    first = videos(video)
    for key in ("first", "worker", "queue", "fetch", "after fetch"):
        stats("video " + key, [p[key] for p in first if key in p])
    stats("all picture fetches", [int(r["host_us"])/1000 for r in video if r["op"] == "picture"])


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("runs", type=Path, nargs="+")
    cli.add_argument("--left", type=int, default=9)
    cli.add_argument("--right", type=int, default=10)
    cli.add_argument("--window", type=int, default=250, help="ms either side of play, seek or replace")
    args = cli.parse_args()
    for run in args.runs:
        report(run, {args.left: 48, args.right: 46}, args.window)
