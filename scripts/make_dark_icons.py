#!/usr/bin/env python3
"""Make the dark-theme copies of CoderBox's icons.

CoderBox's icons are drawn in black (or near-black) line art for the light
theme. In the dark theme (--dark) the same drawings would vanish on the dark
menus and toolbar, so IconPath() loads Resources/media/icons/dark/<name>.svg
instead when that file exists.

This script writes those copies. It finds the icon names the UI code uses
("something.svg" literals in UI/ and Debug/UI/), and for each one recolours:
  black, #000, #2b2b2b, currentColor  -> light grey ink (INK)
  white rims and fills                -> dark grey (PAPER), so a rim that
                                         separates a coloured shape from the
                                         line art still reads as a gap
                                         (except in KEEP_WHITE)
Coloured parts (the blue run triangle, red stop and error badges) stay as
they are. An icon whose recoloured text is unchanged gets no copy.

Run it from the repository root after adding or changing an icon:
    python3 scripts/make_dark_icons.py
"""
import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parent.parent
ICONS = ROOT / "Resources" / "media" / "icons"
DARK = ICONS / "dark"
INK = "#d4d4d4"
PAPER = "#333333"
# Icons whose white is a mark on a coloured shape (the "!" on the red error
# badge), not a rim: their white stays white.
KEEP_WHITE = {"error-next.svg", "error-previous.svg"}

DARK_INK = re.compile(r'(?i)(?<=["\s:])(?:black|#000000|#000|#2b2b2b|currentColor)(?=["\s;])')
WHITE = re.compile(r'(?i)(?<=["\s:])(?:white|#ffffff|#fff)(?=["\s;])')


def used_icons():
    names = set()
    for src in list((ROOT / "UI").glob("*.cpp")) + list((ROOT / "Debug" / "UI").glob("*.cpp")):
        names.update(re.findall(r'"([A-Za-z0-9_-]+\.svg)"', src.read_text(encoding="utf-8")))
        names.update(re.findall(r'media/icons/([A-Za-z0-9_-]+\.svg)"', src.read_text(encoding="utf-8")))
    return sorted(n for n in names if (ICONS / n).is_file())


def darken(svg, keep_white=False):
    out = DARK_INK.sub(INK, svg)
    if not keep_white:
        out = WHITE.sub(PAPER, out)
    # An <svg> root with no fill of its own paints in black by default.
    def root(m):
        tag = m.group(0)
        return tag if re.search(r'\sfill=', tag) else tag[:-1] + f' fill="{INK}">'
    return re.sub(r'<svg\b[^>]*>', root, out, count=1)


def main():
    DARK.mkdir(exist_ok=True)
    wanted = set()
    for name in used_icons():
        svg = (ICONS / name).read_text(encoding="utf-8")
        dark = darken(svg, keep_white=name in KEEP_WHITE)
        if dark != svg:
            (DARK / name).write_text(dark, encoding="utf-8")
            wanted.add(name)
    for old in DARK.glob("*.svg"):          # drop copies of icons no longer used
        if old.name not in wanted:
            old.unlink()
    print(f"{len(wanted)} dark icons in {DARK.relative_to(ROOT)}")


if __name__ == "__main__":
    main()
