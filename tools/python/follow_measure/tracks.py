"""The labelled set for the phase-3 measurement: *.labels.json with sections_done, in the folders
PROGRESS lists, the two duplicates excluded. Writes one audio path per line with T or H."""
import json, os, sys

home = r"C:\Users\ses634"
folders = [r"C:\Users\ses634\Desktop\Projects\Psyight\data", home + r"\Music\mel"] + [
    home + "\\Music\\Musify\\Download\\" + f for f in
    ["DEPURATUS", "Electric", "Hall-of-Purity", "HITECH_UNIVERSE", "MayDecks", r"msi\In_Hyperspace",
     "Psyflow-to-Pixieland", "Samples", "Star Beings"]]
exclude = {os.path.normcase(r"C:\Users\ses634\Desktop\Projects\Psyight\data\Hidden Tribe.wav"),
           os.path.normcase(r"C:\Users\ses634\Desktop\Projects\Psyight\data\Conquest.mp3")}


def fnv1a(b):
    h = 0x811C9DC5
    for c in b:
        h ^= c
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


def held_out(name):
    b = bytes((c + 32 if 65 <= c <= 90 else c) for c in name.encode("utf-8"))
    return fnv1a(b) & 1 == 1


out = []
for folder in folders:
    for root, _, files in os.walk(folder):
        for f in files:
            if not f.endswith(".labels.json"):
                continue
            audio = os.path.join(root, f[: -len(".labels.json")])
            if os.path.normcase(audio) in exclude or not os.path.exists(audio):
                continue
            with open(os.path.join(root, f), encoding="utf-8") as fh:
                labels = json.load(fh)
            if not labels.get("sections_done") or not labels.get("sections"):
                continue
            out.append((audio, "H" if held_out(os.path.basename(audio)) else "T"))
out.sort()
with open(sys.argv[1], "w", encoding="utf-8") as fh:
    for audio, split in out:
        fh.write(f"{split}\t{audio}\n")
print(len(out), "tracks;", sum(s == "T" for _, s in out), "tune,", sum(s == "H" for _, s in out), "held out")
