"""Tables from run.py's outputs. usage: summarise.py <tracks.txt> <out dir> <config> ... [--tracks]"""
import os, re, statistics, sys

tracks_file, out_dir, *configs = sys.argv[1:]
per_track = "--tracks" in configs
configs = [c for c in configs if not c.startswith("--")]
tracks = [line.rstrip("\n").split("\t") for line in open(tracks_file, encoding="utf-8") if line.strip()]


def parse(text):
    r = {}
    if m := re.search(r"kicks: \d+ file, \d+ live, \d+ matched within 20 ms: P [\d.]+, R [\d.]+, F ([\d.]+)", text):
        r["kick_f"] = float(m.group(1))
    if m := re.search(r"tempo measured at ([-\d.]+) s, locked at ([-\d.]+) s", text):
        r["tempo_s"], r["lock_s"] = float(m.group(1)), float(m.group(2))
    if m := re.search(r"within 20 ms ([\d.]+)%; bar position agrees ([\d.]+)%", text):
        r["beat20"], r["bar"] = float(m.group(1)), float(m.group(2))
    if m := re.search(r"beat phase after lock .*?\((\d+) checks\)", text):
        r["checks"] = int(m.group(1))
    if m := re.search(r"boundaries within a bar (\d+) labelled, (\d+) live, (\d+) matched.*bars agreeing (\d+) of (\d+)", text):
        r["lab"], r["det"], r["mat"], r["agree"], r["bars"] = map(int, m.groups())
    if m := re.search(r"first followed at ([-\d.]+) s(?:, first kick at [-\d.]+ s)?; delay (measured|not measured) ([-\d.]+) ms .*fallbacks (\d+), adoptions (\d+)", text):
        r["followed_s"] = float(m.group(1))
        r["delay_ms"] = float(m.group(3)) if m.group(2) == "measured" else None
        r["fallbacks"], r["adoptions"] = int(m.group(4)), int(m.group(5))
    if m := re.search(r"status changes:(.*)", text):
        r["changes"] = m.group(1).strip()
        if d := re.search(r"disagrees@([\d.]+)", r["changes"]):
            r["fell_s"] = float(d.group(1))
    if m := re.search(r"first kick at ([-\d.]+) s", text):
        r["first_kick_s"] = float(m.group(1))
    r["failed"] = "EXIT" in text
    return r


def load(config, i):
    path = os.path.join(out_dir, config, f"{i:02d}.txt")
    if not os.path.exists(path):
        return None
    with open(path, encoding="utf-8", errors="replace") as fh:
        return parse(fh.read())


FIT = "--fit" in sys.argv  # Only tracks whose labelled grid the loop alone agrees with.


def fits(i):
    b = load("base", i)
    return b is not None and b.get("beat20", 0.0) >= 80.0


def row(config, split):
    rs = [load(config, i) for i, (s, _) in enumerate(tracks)
          if split in ("all", s) and (not FIT or fits(i))]
    rs = [r for r in rs if r is not None and not r["failed"]]
    if not rs:
        return None
    lab = sum(r.get("lab", 0) for r in rs)
    det = sum(r.get("det", 0) for r in rs)
    mat = sum(r.get("mat", 0) for r in rs)
    p = mat / det if det else 0.0
    rec = mat / lab if lab else 0.0
    f = 2 * p * rec / (p + rec) if p + rec else 0.0
    agree = sum(r.get("agree", 0) for r in rs)
    bars = sum(r.get("bars", 0) for r in rs)
    lock = [r["lock_s"] for r in rs if r.get("lock_s", -1) >= 0]
    fall = [r.get("fallbacks", 0) for r in rs]
    return {
        "n": len(rs),
        "lock_med": statistics.median(lock) if lock else float("nan"),
        "lock_max": max(lock) if lock else float("nan"),
        "never": sum(1 for r in rs if r.get("lock_s", -1) < 0),
        "bar": statistics.mean(r.get("bar", 0.0) for r in rs),
        "bar_med": statistics.median(r.get("bar", 0.0) for r in rs),
        "beat20": statistics.mean(r.get("beat20", 0.0) for r in rs),
        "kick_f": statistics.mean(r.get("kick_f", 0.0) for r in rs),
        "sec": (p, rec, f),
        "bars_agree": 100.0 * agree / bars if bars else 0.0,
        "fall_tracks": sum(1 for x in fall if x > 0),
        "fall_total": sum(fall),
    }


print("| Config | Split | Tracks | Lock median / max s (never) | Beats within 20 ms | Bar position agrees, mean / median | Kick F | Sections within a bar P / R / F | Bars agreeing | Fallbacks (tracks / total) |")
print("|---|---|---|---|---|---|---|---|---|---|")
for config in configs:
    for split in ("T", "H", "all"):
        r = row(config, split)
        if r is None:
            continue
        name = {"T": "tune", "H": "held out", "all": "all"}[split]
        print(f"| {config} | {name} | {r['n']} | {r['lock_med']:.1f} / {r['lock_max']:.1f} ({r['never']}) | {r['beat20']:.1f}% | "
              f"{r['bar']:.1f}% / {r['bar_med']:.1f}% | {r['kick_f']:.3f} | {r['sec'][0]:.3f} / {r['sec'][1]:.3f} / {r['sec'][2]:.3f} | "
              f"{r['bars_agree']:.1f}% | {r['fall_tracks']} / {r['fall_total']} |")
if "--wrong" in sys.argv:
    # Wrong links: whether and how fast each track fell back (from its first kick when printed).
    for config in configs:
        for split in ("T", "H", "all"):
            delays, missed, n = [], 0, 0
            for i, (s, _) in enumerate(tracks):
                if split not in ("all", s) or (FIT and not fits(i)):
                    continue
                r = load(config, i)
                if r is None:
                    continue
                n += 1
                if "fell_s" not in r:
                    missed += 1
                    continue
                delays.append(r["fell_s"] - r.get("first_kick_s", 0.0))
            if n:
                delays.sort()
                print(f"wrong {config} {split}: {n} tracks, fell back on {n - missed}; after "
                      f"median {statistics.median(delays) if delays else float('nan'):.1f} s, "
                      f"p90 {delays[int(0.9 * (len(delays) - 1))] if delays else float('nan'):.1f} s, "
                      f"max {max(delays) if delays else float('nan'):.1f} s")
if per_track:
    for config in configs:
        print(f"\n{config}:")
        for i, (s, audio) in enumerate(tracks):
            r = load(config, i)
            if r is None:
                continue
            print(f"  {s} {os.path.basename(audio)[:40]:40s} lock {r.get('lock_s', -1):6.1f} bar {r.get('bar', 0):5.1f}% "
                  f"kickF {r.get('kick_f', 0):.3f} sec {r.get('mat', 0)}/{r.get('lab', 0)}/{r.get('det', 0)} "
                  f"bars {r.get('agree', 0)}/{r.get('bars', 0)} fb {r.get('fallbacks', '-')} delay {r.get('delay_ms')} {r.get('changes', '')}")
