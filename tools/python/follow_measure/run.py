"""Runs psyight_live_check over the labelled set, a configuration at a time, in parallel.
usage: run.py <tracks.txt> <out dir> <workers> <split T|H|all> <name>=<exe>|<args...> ...
Each output goes to <out dir>/<name>/<index>.txt; existing outputs are kept (resumable)."""
import os, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

CWD = r"C:\Users\ses634\Desktop\Projects\Psyight"  # data/m4/student.weights is relative.
tracks_file, out_dir, workers, split = sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4]
configs = []
for spec in sys.argv[5:]:
    name, rest = spec.split("=", 1)
    exe, *args = rest.split("|")
    configs.append((name, exe, [a for a in args if a]))
tracks = [line.rstrip("\n").split("\t") for line in open(tracks_file, encoding="utf-8") if line.strip()]
jobs = []
for name, exe, args in configs:
    os.makedirs(os.path.join(out_dir, name), exist_ok=True)
    for i, (s, audio) in enumerate(tracks):
        if split != "all" and s != split:
            continue
        path = os.path.join(out_dir, name, f"{i:02d}.txt")
        if not os.path.exists(path):
            jobs.append((exe, audio, args, path))


def run(job):
    exe, audio, args, path = job
    r = subprocess.run([exe, audio] + args, cwd=CWD, capture_output=True)
    with open(path + ".tmp", "wb") as fh:
        fh.write(r.stdout)
        if r.returncode != 0:
            fh.write(b"EXIT %d\n" % r.returncode + r.stderr)
    os.replace(path + ".tmp", path)
    return r.returncode


with ThreadPoolExecutor(workers) as pool:
    codes = list(pool.map(run, jobs))
print(len(jobs), "runs,", sum(c != 0 for c in codes), "failed")
