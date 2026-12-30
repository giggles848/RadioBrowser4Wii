#!/usr/bin/env python3
"""Collects the Noto fonts used for other writing systems.

Copies them into fonts/ (which goes next to boot.dol on the SD card) and writes
source/fonttable.h, a list saying which file holds which characters.

Needs the fontTools module and the Noto fonts (Debian or Ubuntu packages
fonts-noto-core and fonts-noto-cjk).  Run it from the project folder.
Newer fonts from https://github.com/notofonts/notofonts.github.io can be put in
noto-extra/, and are used in place of the packaged ones of the same name.
"""
import glob, os, shutil
from fontTools.ttLib import TTFont
from fontTools import unicodedata

CORE = "/usr/share/fonts/truetype/noto"
CJK = "/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc"
SKIP = ("Display", "Mono", "Unjoined", "Looped", "Kufi", "Naskh", "Nastaliq", "Rashi", 
        "TifinaghA", "TifinaghG", "TifinaghH", "TifinaghR", "TifinaghS", "TifinaghT", "TraditionalNushu")
FIRST = ["NotoSans", "NotoSansArabic", "NotoSansHebrew", "NotoSansDevanagari", "NotoSansBengali", "NotoSansThai"]

EXTRA = "noto-extra"

def best(family):
    for folder in (EXTRA, CORE):
        for weight in ("Bold", "Regular"):
            p = f"{folder}/{family}-{weight}.ttf"
            if os.path.exists(p):
                return p

def families(prefix):
    names = {os.path.basename(p).split("-")[0] for d in (CORE, EXTRA) for p in glob.glob(f"{d}/{prefix}*.ttf")}
    return sorted(n for n in names if not any(s in n for s in SKIP))

order = FIRST + [f for f in families("NotoSans") if f not in FIRST]
paths = [best(f) for f in order] + [CJK] + [best(f) for f in families("NotoSerif")]

os.makedirs("fonts", exist_ok=True)
cmaps = {p: TTFont(p, fontNumber=0, lazy=True).getBestCmap() for p in paths if p}

def own_family(path):
    return os.path.basename(path).split("-")[0].replace("NotoSans", "").replace("NotoSerif", "")

# First every font takes the letters of the script it is named for (some fonts also carry a few
# letters of a neighbor), then whatever is still missing goes to the first font that has it.
claim = {}
for path, cmap in cmaps.items():
    for c in cmap:
        if unicodedata.script_name(unicodedata.script(c)).replace("_", "").replace(" ", "") == own_family(path):
            claim.setdefault(c, path)
for path, cmap in cmaps.items():
    # a serif font is only worth carrying for a script no sans font has
    if "Serif" in os.path.basename(path) and "CJK" not in path:
        if sum(c > 0x0900 and not 0x2000 <= c < 0x3000 and c not in claim
               and not any(c in m for p, m in cmaps.items() if "Serif" not in os.path.basename(p)) for c in cmap) < 20:
            continue
    for c in cmap:
        if c >= 0x20:
            claim.setdefault(c, path)

owner, files = {}, []
for path in cmaps:
    mine = [c for c, p in claim.items() if p == path and c >= 0x20]
    if not mine:
        continue
    for c in mine:
        owner[c] = len(files)
    files.append(os.path.basename(path))
    shutil.copy(path, "fonts/" + files[-1])

ranges = []
for c in sorted(owner):
    if ranges and ranges[-1][1] == c - 1 and ranges[-1][2] == owner[c]:
        ranges[-1][1] = c
    else:
        ranges.append([c, c, owner[c]])

with open("source/fonttable.h", "w") as out:
    out.write("/* Made by tools/fonts.py. Do not edit by hand. */\n")
    out.write(f"#define FALLBACK_FONTS {len(files)}\n")
    out.write("static const char *const FALLBACK_FILE[FALLBACK_FONTS] = {\n")
    out.writelines(f'    "{f}",\n' for f in files)
    out.write("};\n")
    out.write("static const struct { unsigned lo, hi; unsigned char font; } FALLBACK_RANGE[] = {\n")
    out.writelines(f"    {{ 0x{a:X}, 0x{b:X}, {f} }},\n" for a, b, f in ranges)
    out.write("};\n")

size = sum(os.path.getsize("fonts/" + f) for f in files)
print(len(files), "fonts,", len(ranges), "ranges,", len(owner), "characters,", size // 1024, "KB")
