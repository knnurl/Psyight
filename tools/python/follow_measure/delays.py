"""The delay estimate: late30's measured delay minus ideal's, per track (expected 30 ms)."""
import os, re, statistics, sys

tracks_file, out_dir = sys.argv[1:3]
tracks = [line.rstrip("\n").split("\t") for line in open(tracks_file, encoding="utf-8") if line.strip()]
pat = re.compile(r"delay (measured|not measured) ([-\d.]+) ms \(known at ([-\d.]+) s\)")
first = re.compile(r"first kick at ([-\d.]+) s")
diffs, known_after = [], []
for i, (s, audio) in enumerate(tracks):
    vals = {}
    for c in ("ideal", "late30"):
        p = os.path.join(out_dir, c, f"{i:02d}.txt")
        if not os.path.exists(p):
            continue
        text = open(p, encoding="utf-8", errors="replace").read()
        m, f = pat.search(text), first.search(text)
        if m and m.group(1) == "measured":
            vals[c] = float(m.group(2))
            if c == "late30" and f:
                known_after.append(float(m.group(3)) - float(f.group(1)))
    if len(vals) == 2:
        diffs.append(vals["late30"] - vals["ideal"])
diffs.sort()
err = sorted(abs(d - 30.0) for d in diffs)
print(f"{len(diffs)} tracks: late30 minus ideal delay median {statistics.median(diffs):.1f} ms, "
      f"|error from 30| median {statistics.median(err):.1f} ms, max {err[-1]:.1f} ms; "
      f"delay known after the first kick: median {statistics.median(known_after):.1f} s, "
      f"max {max(known_after):.1f} s")
