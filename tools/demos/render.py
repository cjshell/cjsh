#!/usr/bin/env python3

# render.py
#
# This file is part of cjsh, CJ's Shell
#
# MIT License
#
# Copyright (c) 2026 Caden Finley
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in all
# copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
# SOFTWARE.

"""Render tmux capture-pane -e frames into one looping animated SVG."""

import os
import re
import unicodedata
from xml.sax.saxutils import escape

FONT, CW, LH, BASE = 14, 8.4, 18, 13.5
PAD = 16
BG, FG = "#151821", "#d9dde8"
ANSI = ["#3a4052", "#ec8088", "#8ccf9b", "#ebc76a", "#8fa3ee", "#c79bea", "#82cbd2", "#d9dde8",
        "#7b839a", "#f39ba1", "#a9dfb5", "#f2d891", "#abb9f5", "#d8b6f2", "#a5dfe4", "#ffffff"]


def xterm256(n):
    if n < 16:
        return ANSI[n]
    if n < 232:
        n -= 16
        lv = [0, 95, 135, 175, 215, 255]
        return "#%02x%02x%02x" % (lv[n // 36], lv[n // 6 % 6], lv[n % 6])
    v = 8 + (n - 232) * 10
    return "#%02x%02x%02x" % (v, v, v)


def color(params, i):
    """Parse an extended color at params[i] (the 38/48 code). Returns (color, next index)."""
    if i + 1 < len(params) and params[i + 1] == 5 and i + 2 < len(params):
        return xterm256(params[i + 2]), i + 3
    if i + 1 < len(params) and params[i + 1] == 2 and i + 4 < len(params):
        return "#%02x%02x%02x" % tuple(params[i + 2:i + 5]), i + 5
    return None, len(params)


SGR = re.compile(r"\x1b\[([0-9;:]*)m")
ATTR = {1: "b", 2: "d", 3: "i", 4: "u", 7: "r", 9: "s"}
OFF = {22: "bd", 23: "i", 24: "u", 27: "r", 29: "s"}


def parse_row(row):
    """Return a list of (col, text, style) runs. style = (fg, bg, attrs, underline color)."""
    fg = bg = uc = None
    attrs, cells, col = set(), [], 0
    pos = 0
    for m in list(SGR.finditer(row)) + [None]:
        end = m.start() if m else len(row)
        for ch in row[pos:end]:
            w = 2 if unicodedata.east_asian_width(ch) in "WF" else 1
            cells.append((col, ch, (fg, bg, frozenset(attrs), uc if "u" in attrs else None)))
            col += w
        if not m:
            break
        pos = m.end()
        # colon subparameters (4:3 curly underline) count as their first value
        ps = [int(p.split(":")[0] or 0) for p in (m.group(1) or "0").split(";")]
        i = 0
        while i < len(ps):
            p = ps[i]
            if p == 0:
                fg = bg = uc = None
                attrs = set()
            elif p in ATTR:
                attrs.add(ATTR[p])
            elif p in OFF:
                attrs -= set(OFF[p])
            elif 30 <= p <= 37:
                fg = ANSI[p - 30]
            elif 90 <= p <= 97:
                fg = ANSI[p - 82]
            elif 40 <= p <= 47:
                bg = ANSI[p - 40]
            elif 100 <= p <= 107:
                bg = ANSI[p - 92]
            elif p == 39:
                fg = None
            elif p == 49:
                bg = None
            elif p == 59:
                uc = None
            elif p in (38, 48, 58):
                c, i = color(ps, i)
                if p == 38:
                    fg = c
                elif p == 48:
                    bg = c
                else:
                    uc = c
                continue
            i += 1
    # merge cells into runs; non-ASCII glyphs get their own run so they sit on the grid
    runs = []
    for c, ch, st in cells:
        if runs and runs[-1][2] == st and ch.isascii() and runs[-1][1][-1:].isascii() \
                and runs[-1][0] + len(runs[-1][1]) == c:
            runs[-1][1] += ch
        else:
            runs.append([c, ch, st])
    return runs


classes = {}


def cls(fg, attrs):
    key = (fg, attrs)
    if key not in classes:
        rules = [f"fill:{fg}"]
        if "b" in attrs:
            rules.append("font-weight:bold")
        if "i" in attrs:
            rules.append("font-style:italic")
        if "d" in attrs:
            rules.append("opacity:.55")
        if "s" in attrs:
            rules.append("text-decoration:line-through")
        classes[key] = (f"c{len(classes)}", ";".join(rules))
    return classes[key][0]


def render_row(row):
    out = []
    for col, text, (fg, bg, attrs, uc) in parse_row(row):
        if "r" in attrs:
            fg, bg = bg or BG, fg or FG
        x = round(col * CW, 2)
        n = len(text) if text.isascii() else 2 if unicodedata.east_asian_width(text) in "WF" else 1
        if bg:
            out.append(f'<rect x="{x}" width="{round(n * CW, 2)}" height="{LH}" fill="{bg}"/>')
        if "u" in attrs:
            # SVG text ignores underline colors, so draw the line
            out.append(f'<rect x="{x}" y="{BASE + 2}" width="{round(n * CW, 2)}" height="1.2" fill="{uc or fg or FG}"/>')
        if not text.strip():
            continue
        tl = f' textLength="{round(n * CW, 2)}"' if n > 1 and text.isascii() else ""
        out.append(f'<text x="{x}" y="{BASE}" class="{cls(fg or FG, attrs)}"{tl}>{escape(text)}</text>')
    return "".join(out)


LICENSE = """This file is part of cjsh, CJ's Shell

MIT License

Copyright (c) 2026 Caden Finley

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE."""


def render(data, out_path):
    """Write data (w, h, end, frames) as an animated SVG to out_path."""
    name = out_path.rsplit("/", 1)[-1]
    header = f'<?xml version="1.0"?>\n<!--\n  {name}\n\n' + "\n".join(
        ("  " + line).rstrip() for line in LICENSE.split("\n")) + "\n-->\n"
    classes.clear()
    w, h, frames = data["w"], data["h"], data["frames"]
    # Start with the first output, because an empty terminal looks like a recording that did not load.
    shift = next(f["t"] for f in frames if any(r.strip() for r in f["rows"]))
    frames = [f for f in frames if f["t"] >= shift]
    total = data["end"] - shift
    times = [(f["t"] - shift) / total * 100 for f in frames]

    # A browser lays out every element before it shows the recording. Give each row its own reel that
    # contains only the changes of that row, because a reel of full screens repeats most of the text.
    reels, keyframes = [], []
    # Firefox draws a short reel in advance as a separate layer, which delays the first frame. Put a full
    # screen between the contents of a row to make each reel too tall for this.
    step = h * LH

    def animate(name, values):
        """Add an animation that shows each of the values, one for each frame, as a transform."""
        keys = [f"{t:.3f}%{{transform:translate({value})}}" for i, (t, value) in enumerate(zip(times, values))
                if not i or value != values[i - 1]]
        keyframes.append(f"@keyframes {name}{{{''.join(keys)}100%{{transform:translate({values[-1]})}}}}"
                         f".{name}{{animation-name:{name}}}")

    # Move a hidden cursor out of view.
    animate("cursor", [f"{round(f['cx'] * CW, 2)}px,{f['cy'] * LH}px" if f["cur"] else f"0,{-2 * LH}px" for f in frames])
    reels.append(f'<rect class="reel cursor" width="{CW}" height="{LH}"/>')
    for r in range(h):
        # Compare what each row draws, because different escape sequences can draw the same row.
        drawn, contents, offsets = {"": ""}, {}, []
        for f in frames:
            row = f["rows"][r] if r < len(f["rows"]) else ""
            if row not in drawn:
                drawn[row] = render_row(row)
            offsets.append(f"0,{-contents.setdefault(drawn[row], len(contents)) * step}px")
        if not any(contents):
            continue
        film = "".join(f'<g transform="translate(0 {i * step + LH / 2:g})">{content}</g>'
                       for content, i in contents.items() if content)
        if len(contents) > 1:
            animate(f"row{r}", offsets)
            film = f'<g class="reel row{r}">{film}</g>'
        # Half a line of space above and below each row keeps tall glyphs in view.
        reels.append(f'<svg y="{r * LH - LH / 2:g}" height="{2 * LH}">{film}</svg>')

    sw, sh = round(w * CW + 2 * PAD), round(h * LH + 2 * PAD)
    # An embedded object can load the site font. An image uses the fallback fonts.
    font = os.path.relpath("docs/src/assets/fonts/geist-mono.woff2", os.path.dirname(out_path) or ".")
    css = "".join(f".{n}{{{r}}}" for n, r in classes.values())
    svg = f"""{header}<svg xmlns="http://www.w3.org/2000/svg" width="{sw}" height="{sh}" viewBox="0 0 {sw} {sh}" preserveAspectRatio="xMinYMin" xml:space="preserve" font-family="'Geist Mono','SF Mono',SFMono-Regular,Menlo,Consolas,'DejaVu Sans Mono','Liberation Mono',monospace" font-size="{FONT}">
<style>@font-face{{font-family:"Geist Mono";font-weight:100 900;src:url({font})}}.reel{{animation:{total:.2f}s steps(1,end) infinite}}{"".join(keyframes)}text{{white-space:pre}}.cursor{{fill:{FG};opacity:.45}}{css}</style>
<rect width="{sw}" height="{sh}" fill="{BG}"/>
<svg x="{PAD}" y="{PAD}" width="{round(w * CW)}" height="{h * LH}">{"".join(reels)}</svg>
</svg>
"""
    with open(out_path, "w", encoding="utf-8") as f:
        f.write(svg)
    print(f"{len(frames)} frames, {total:.1f}s, {len(svg) / 1024:.0f} KiB")

