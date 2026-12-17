#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later

"""Writes Lyra's orbital lyre + Vega star emblem:

  app/res/drawable/ic_launcher_foreground.xml   full-colour adaptive icon layer
  app/res/drawable/ic_launcher_monochrome.xml   single-colour themed icon layer
  assets/lyra-logo.svg                          static mark for web/docs
  assets/lyra-boot.svg                          matching orbital + constellation animation

Everything sits around the same centre (0, -38) inside [-116, 116] x [-150, 74]
as BootAnimation.java, keeping an independent trademarked design (TRADEMARKS.md).

usage: python3 tools/gen_logo.py
"""

import math
import os

GREEN = "#3DDC84"
MINT = "#86EFAC"
WHITE = "#F5F5F7"
BLACK = "#000000"

CX, CY = 0.0, -38.0
WIDTH, TOP, BOTTOM = 232.0, -150.0, 74.0
FRAME = 512
FRAME_CORNER = 112
VIEWPORT = 108.0
SCALE = 0.24
OFFSET_Y = VIEWPORT / 2 - (TOP + BOTTOM) / 2 * SCALE

ORBIT_R = 94.0
ORBIT_STROKE = 10.5
LYRE_STROKE = 11.0
STRING_STROKE = 5.0

# 4-point Vega star at (0, -106) and constellation chord nodes
VEGA_Y = -106.0
VEGA_R = 24.0
VEGA_INNER = 5.0

STARS = [
    (-40.0, -74.0, 6.2),
    (40.0, -74.0, 6.2),
    (-22.0, -2.0, 5.2),
    (22.0, -2.0, 5.2),
]

STRINGS_X = (-20.0, 0.0, 20.0)


def n(x):
    s = f"{x:.2f}".rstrip("0").rstrip(".")
    return "0" if s == "-0" else s


def arc_path(r, a0_deg, a1_deg):
    a0 = math.radians(a0_deg)
    a1 = math.radians(a1_deg)
    x0, y0 = CX + r * math.cos(a0), CY + r * math.sin(a0)
    x1, y1 = CX + r * math.cos(a1), CY + r * math.sin(a1)
    large = 1 if abs(a1_deg - a0_deg) > 180 else 0
    return f"M{n(x0)},{n(y0)}A{n(r)},{n(r)} 0 {large} 1 {n(x1)},{n(y1)}"


def lyre_frame_path():
    # Open U-shaped geometric harp cradle with subtly flared top horns.
    return (
        f"M-42,-74"
        f"C-60,-52 -62,-16 -52,6"
        f"C-42,28 -22,36 0,36"
        f"C22,36 42,28 52,6"
        f"C62,-16 60,-52 42,-74"
    )


def crossbar_path():
    return "M-40,-60Q0,-52 40,-60"


def strings_path():
    # Three vertical harmonic chords between the upper curve and lower soundboard.
    parts = []
    for x, top_y, bot_y in ((-20.0, -56.0, 14.0), (0.0, -55.0, 18.0), (20.0, -56.0, 14.0)):
        parts.append(f"M{n(x)},{n(top_y)}L{n(x)},{n(bot_y)}")
    return "".join(parts)


def soundboard_path():
    return "M-26,14Q0,24 26,14"


def star4_path(cx, cy, outer_r, inner_r):
    pts = [
        (cx, cy - outer_r),
        (cx + inner_r, cy - inner_r),
        (cx + outer_r, cy),
        (cx + inner_r, cy + inner_r),
        (cx, cy + outer_r),
        (cx - inner_r, cy + inner_r),
        (cx - outer_r, cy),
        (cx - inner_r, cy - inner_r),
    ]
    d = [f"M{n(pts[0][0])},{n(pts[0][1])}"]
    for px, py in pts[1:]:
        d.append(f"L{n(px)},{n(py)}")
    d.append("Z")
    return "".join(d)


def disc_path(cx, cy, r):
    return (
        f"M{n(cx - r)},{n(cy)}"
        f"A{n(r)},{n(r)} 0 1 0 {n(cx + r)},{n(cy)}"
        f"A{n(r)},{n(r)} 0 1 0 {n(cx - r)},{n(cy)}Z"
    )


ORBIT_ARCS = arc_path(ORBIT_R, -52, 72) + arc_path(ORBIT_R, 128, 252)
LYRE_PATH = lyre_frame_path()
CROSSBAR_PATH = crossbar_path()
STRINGS_PATH = strings_path()
SOUNDBOARD_PATH = soundboard_path()
VEGA_PATH = star4_path(0.0, VEGA_Y, VEGA_R, VEGA_INNER)
NODES_PATH = "".join(disc_path(sx, sy, sr) for sx, sy, sr in STARS)


def drawable(kind, layers):
    inner = "\n".join(f"        {line}" for line in layers)
    return f"""<?xml version="1.0" encoding="utf-8"?>
<!-- Written by tools/gen_logo.py: the Lyra constellation emblem, {kind}. -->
<vector xmlns:android="http://schemas.android.com/apk/res/android"
    android:width="108dp"
    android:height="108dp"
    android:viewportWidth="108"
    android:viewportHeight="108">
    <group
        android:translateX="54"
        android:translateY="{n(OFFSET_Y)}"
        android:scaleX="{SCALE}"
        android:scaleY="{SCALE}">
{inner}
    </group>
</vector>
"""


def v_stroke(color, width, data):
    return (
        f'<path android:strokeColor="{color}" android:strokeWidth="{n(width)}" '
        f'android:strokeLineCap="round" android:strokeLineJoin="round" android:pathData="{data}" />'
    )


def v_fill(color, data):
    return f'<path android:fillColor="{color}" android:pathData="{data}" />'


def svg_wrap(label, body):
    half = FRAME // 2
    scale = (FRAME * 0.66) / WIDTH
    y_center = (TOP + BOTTOM) / 2
    return f"""<svg xmlns="http://www.w3.org/2000/svg" viewBox="{-half} {-half} {FRAME} {FRAME}" width="{FRAME}" height="{FRAME}" role="img" aria-label="{label}">
<!-- Written by tools/gen_logo.py. -->
<title>{label}</title>
<rect x="{-half}" y="{-half}" width="{FRAME}" height="{FRAME}" rx="{FRAME_CORNER}" fill="{BLACK}"/>
<g transform="translate(0 {n(-y_center * scale)}) scale({n(scale)})">
{body}
</g>
</svg>
"""


def s_stroke(color, width, data, extra=""):
    attrs = f'stroke="{color}" stroke-width="{n(width)}" stroke-linecap="round" stroke-linejoin="round" fill="none" d="{data}"'
    return f"<path {attrs}>{extra}</path>" if extra else f"<path {attrs}/>"


def s_fill(color, data, extra=""):
    attrs = f'fill="{color}" d="{data}"'
    return f"<path {attrs}>{extra}</path>" if extra else f"<path {attrs}/>"


def logo_svg():
    return svg_wrap(
        "Lyra: an orbital lyre emblem crowned by Vega",
        "\n".join([
            s_stroke(GREEN, ORBIT_STROKE, ORBIT_ARCS),
            s_stroke(GREEN, LYRE_STROKE, LYRE_PATH),
            s_stroke(MINT, STRING_STROKE, CROSSBAR_PATH + STRINGS_PATH + SOUNDBOARD_PATH),
            s_fill(WHITE, NODES_PATH),
            s_fill(WHITE, VEGA_PATH),
        ]),
    )


def boot_svg():
    anim_ring = '<animate attributeName="opacity" values="0.25;1;0.75;1" dur="4.3s" repeatCount="indefinite"/>'
    anim_star = '<animate attributeName="opacity" values="0;0;1;0.82;1" keyTimes="0;0.35;0.7;0.85;1" dur="4.3s" repeatCount="indefinite"/>'
    return svg_wrap(
        "Lyra boot animation: orbital rings align and the Vega star illuminates",
        "\n".join([
            s_stroke(GREEN, ORBIT_STROKE, ORBIT_ARCS, anim_ring),
            s_stroke(GREEN, LYRE_STROKE, LYRE_PATH),
            s_stroke(MINT, STRING_STROKE, CROSSBAR_PATH + STRINGS_PATH + SOUNDBOARD_PATH),
            s_fill(WHITE, NODES_PATH, anim_star),
            s_fill(WHITE, VEGA_PATH, anim_star),
        ]),
    )


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    out = os.path.join(root, "app/res/drawable")
    assets = os.path.join(root, "assets")
    os.makedirs(assets, exist_ok=True)
    with open(os.path.join(assets, "lyra-logo.svg"), "w") as f:
        f.write(logo_svg())
    with open(os.path.join(assets, "lyra-boot.svg"), "w") as f:
        f.write(boot_svg())
    with open(f"{out}/ic_launcher_foreground.xml", "w") as f:
        f.write(drawable("in its colours", [
            v_stroke(GREEN, ORBIT_STROKE, ORBIT_ARCS),
            v_stroke(GREEN, LYRE_STROKE, LYRE_PATH),
            v_stroke(MINT, STRING_STROKE, CROSSBAR_PATH + STRINGS_PATH + SOUNDBOARD_PATH),
            v_fill(WHITE, NODES_PATH),
            v_fill(WHITE, VEGA_PATH),
        ]))
    with open(f"{out}/ic_launcher_monochrome.xml", "w") as f:
        f.write(drawable("in one colour", [
            v_stroke(WHITE, ORBIT_STROKE, ORBIT_ARCS),
            v_stroke(WHITE, LYRE_STROKE, LYRE_PATH),
            v_stroke(WHITE, STRING_STROKE, CROSSBAR_PATH + STRINGS_PATH + SOUNDBOARD_PATH),
            v_fill(WHITE, NODES_PATH),
            v_fill(WHITE, VEGA_PATH),
        ]))


if __name__ == "__main__":
    main()
