"""Lock time measured from the first kick (the ideal run prints it; the kicks are the same)."""
import os, re, statistics, sys

tracks_file, out_dir, base, ideal = sys.argv[1:5]
tracks = [line.rstrip("\n").split("\t") for line in open(tracks_file, encoding="utf-8") if line.strip()]
for split in ("T", "H", "all"):
    base_s, ideal_s = [], []
    for i, (s, _) in enumerate(tracks):
        if split not in ("all", s):
            continue
        texts = []
        for c in (base, ideal):
            p = os.path.join(out_dir, c, f"{i:02d}.txt")
            texts.append(open(p, encoding="utf-8", errors="replace").read() if os.path.exists(p) else "")
        f = re.search(r"first kick at ([-\d.]+) s", texts[1])
        lb = re.search(r"locked at ([-\d.]+) s", texts[0])
        li = re.search(r"locked at ([-\d.]+) s", texts[1])
        if f and lb and li:
            base_s.append(float(lb.group(1)) - float(f.group(1)))
            ideal_s.append(float(li.group(1)) - float(f.group(1)))
    if base_s:
        print(f"{split}: {len(base_s)} tracks; locked after the first kick: {base} median {statistics.median(base_s):.1f} s "
              f"(max {max(base_s):.1f}), {ideal} median {statistics.median(ideal_s):.1f} s (max {max(ideal_s):.1f})")
