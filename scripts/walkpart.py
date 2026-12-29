#!/usr/bin/env python3
"""Read the [walkpart] lines of Switch stderr logs (PS2_DEKO_WALKPART=1) and grade a flight against its bars.

    python3 scripts/walkpart.py park-a1.log park-a2.log race1.log race2.log
    python3 scripts/walkpart.py --aa off1.log:off on1.log:on off2.log:on on2.log:off   # A/A overhead, boots labelled on/off

One table per log: each part's median and p90 in ms per present (the median over the log's 300-present windows of each window's
median and p90) and its mean, with the share of the total. The first window is left out by default (--skip 1): it holds the start
of the scene. The parts are exclusive, so the total's mean below is the sum of the part means by construction (the log line
carries no separate total mean to check it against); when PS2_DEKO_PRESENTLOG was on too, the script checks the walkpart total
median against the [present] period median, which is the reconcile bar (within 5 %). The three GPU waits are summed into one line, because together they are the answer to "is the
walk waiting on the GPU or doing work".

--aa compares boots by label: the mean [present] period of the boots labelled "on" minus those labelled "off" is the instrument's
overhead, and parts smaller than twice that are marked inconclusive. Both kinds of boot need PS2_DEKO_PRESENTLOG=1 for this,
since an "off" boot prints no [walkpart] line.

Logs are read as latin-1: Switch logs can carry NUL-damaged lines that are not valid UTF-8. Standard library only.
"""
import argparse
import re
import statistics
import sys

WAITS = ("slot_wait", "inflight", "frame_wait")
WALK_RE = re.compile(r"\[walkpart\] presents (\d+), last (\d+), ms median/p90: total ([\d.]+)/([\d.]+)(.*)")
PART_RE = re.compile(r"\|\s*([a-z_]+) ([\d.]+)/([\d.]+) mean ([\d.]+)")
PERIOD_RE = re.compile(r"\[present\] summary at frame \d+ \(last 300\):.*period median (\d+) us p90 (\d+) us")


def read_log(path, skip):
    with open(path, "rb") as f:
        text = f.read().decode("latin-1")
    windows, periods = [], []
    for line in text.splitlines():
        m = WALK_RE.search(line)
        if m:
            parts = {name: (float(med), float(p90), float(mean)) for name, med, p90, mean in PART_RE.findall(m.group(5))}
            windows.append({"total": (float(m.group(3)), float(m.group(4))), "parts": parts})
            continue
        m = PERIOD_RE.search(line)
        if m:
            periods.append(int(m.group(1)) / 1000.0)
    return windows[skip:], periods[skip:]


def summarize(path, windows, periods):
    if not windows:
        print(f"{path}: no [walkpart] windows (was PS2_DEKO_WALKPART=1 set, and did the run reach 300 presents past --skip?)")
        return None
    names = list(windows[0]["parts"])
    total_med = statistics.median(w["total"][0] for w in windows)
    total_p90 = statistics.median(w["total"][1] for w in windows)
    means = {n: statistics.mean(w["parts"][n][2] for w in windows) for n in names}
    total_mean = sum(means.values())
    print(f"{path}: {len(windows)} windows of 300 presents, total median {total_med:.2f} ms, p90 {total_p90:.2f} ms, mean {total_mean:.2f} ms")
    print(f"  {'part':<12} {'median':>8} {'p90':>8} {'mean':>8} {'share':>7}")
    for n in sorted(names, key=lambda n: -means[n]):
        med = statistics.median(w["parts"][n][0] for w in windows)
        p90 = statistics.median(w["parts"][n][1] for w in windows)
        share = 100.0 * means[n] / total_mean if total_mean else 0.0
        print(f"  {n:<12} {med:8.2f} {p90:8.2f} {means[n]:8.2f} {share:6.1f}%")
    waits = sum(means.get(n, 0.0) for n in WAITS)
    print(f"  GPU waits (slot_wait + inflight + frame_wait) mean {waits:.2f} ms, {100.0 * waits / total_mean if total_mean else 0:.1f}% of the walk")
    image = means.get("image", 0.0) + means.get("emit_pre", 0.0) + means.get("upload", 0.0)
    print(f"  image + emit_pre + upload mean {image:.2f} ms (image-split gate: 2 ms at race, 1.5 ms at park, on medians: check the rows above)")
    if periods:
        period = statistics.median(periods)
        off = 100.0 * (total_med - period) / period if period else 0.0
        verdict = "within 5 %" if abs(off) <= 5.0 else "OFF BY MORE THAN 5 %: INCONCLUSIVE"
        print(f"  reconcile: walkpart total median {total_med:.2f} ms vs [present] period median {period:.2f} ms ({off:+.1f} %), {verdict}")
    else:
        print("  reconcile: no [present] summaries in this log (set PS2_DEKO_PRESENTLOG=1 to check the total against the period)")
    return {"means": means, "total_mean": total_mean}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("logs", nargs="+", help="stderr logs; with --aa, each as path:on or path:off")
    ap.add_argument("--skip", type=int, default=1, help="leading 300-present windows to leave out (default 1)")
    ap.add_argument("--aa", action="store_true", help="A/A overhead: compare [present] periods of boots labelled on and off")
    args = ap.parse_args()
    if not args.aa:
        for path in args.logs:
            windows, periods = read_log(path, args.skip)
            summarize(path, windows, periods)
            print()
        return 0
    period_by = {"on": [], "off": []}
    walks = []
    for spec in args.logs:
        path, _, label = spec.rpartition(":")
        if label not in period_by or not path:
            sys.exit(f"--aa needs path:on or path:off, got {spec!r}")
        windows, periods = read_log(path, args.skip)
        if not periods:
            sys.exit(f"{path}: no [present] summaries; both kinds of A/A boot need PS2_DEKO_PRESENTLOG=1")
        period_by[label].append(statistics.median(periods))
        if label == "on":
            s = summarize(path, windows, periods)
            if s:
                walks.append(s)
            print()
    if not period_by["on"] or not period_by["off"]:
        sys.exit("--aa needs at least one boot of each label")
    overhead = statistics.mean(period_by["on"]) - statistics.mean(period_by["off"])
    spread = max(period_by["off"]) - min(period_by["off"]) if len(period_by["off"]) > 1 else float("nan")
    print(f"A/A: period mean on {statistics.mean(period_by['on']):.2f} ms, off {statistics.mean(period_by['off']):.2f} ms, overhead {overhead:+.2f} ms per present"
          f" (off-boot spread {spread:.2f} ms)")
    print("  bar: overhead at most 0.5 ms (over 1 ms is INCONCLUSIVE)" + ("" if overhead <= 0.5 else ": NOT MET"))
    if walks:
        floor = 2.0 * max(overhead, 0.0)
        names = walks[0]["means"]
        small = sorted(n for n in names if statistics.mean(w["means"][n] for w in walks) < floor)
        print(f"  parts under 2x the overhead ({floor:.2f} ms), inconclusive: {', '.join(small) if small else 'none'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
