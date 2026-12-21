#!/usr/bin/env python3
"""report.py OUT...: medians and ranges of pair.py's rows, B against A."""
import json, sys
from statistics import median
rows = [json.loads(l) for d in sys.argv[1:] for l in open(d + "/rows.jsonl")]
def table(kind, fields):
    whats = list(dict.fromkeys(r["what"] for r in rows if r["kind"] == kind))
    for f, unit in fields:
        print(f"\n| {kind}: {f}, {unit} | A | B | B - A | B/A | ranges |\n|---|---|---|---|---|---|")
        for w in whats:
            v = {s: [r[f] for r in rows if r["kind"] == kind and r["what"] == w and r["side"] == s] for s in "AB"}
            if not v["A"] or not v["B"]: continue
            a, b = median(v["A"]), median(v["B"])
            apart = max(v["A"]) < min(v["B"]) or max(v["B"]) < min(v["A"])
            print(f"| {w} (n={len(v['A'])}) | {a:.2f} | {b:.2f} | {b-a:+.2f} | {100*(b/a-1):+.1f}% | {min(v['A']):.2f}-{max(v['A']):.2f} / {min(v['B']):.2f}-{max(v['B']):.2f}{'' if apart else ' (overlap)'} |")
table("run", [("wall", "s"), ("cpu", "CPU-s"), ("peakMB", "MB (largest process)")])
table("memory", [("Rss", "MB"), ("VmHWM", "MB")])
