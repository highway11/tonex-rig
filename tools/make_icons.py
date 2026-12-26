#!/usr/bin/env python3
#  Copyright (C) 2026  buzzyc (fork of TonexOneController by Greg Smith)
#
#  Licensed under the Apache License, Version 2.0 (the "License");
#  you may not use this file except in compliance with the License.
#  You may obtain a copy of the License at
#
#          http://www.apache.org/licenses/LICENSE-2.0
#
#  Unless required by applicable law or agreed to in writing, software
#  distributed under the License is distributed on an "AS IS" BASIS,
#  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
#  See the License for the specific language governing permissions and
#  limitations under the License.
"""Draws firmware/main/fx_icons.c: a one-colour picture for each kind of effect, and for an amp.

From TonexOneController-OpenRig (source/main/openrig_icons.py, https://github.com/buzzyc/TonexOneController-OpenRig).
Changed here: one size, the table by OpenRig's category numbers, and the output's names.

    python tools/make_icons.py
"""

import math
import pathlib

SIZE = 48
SUPERSAMPLE = 4
STROKE = 0.085


def seg(a, b):
    return ("seg", a, b)


def ring(c, r):
    return ("ring", c, r)


def disc(c, r):
    return ("disc", c, r)


def poly(points):
    return ("poly", points)


def arc(c, r, start, end):
    return ("arc", c, r, math.radians(start), math.radians(end))


def polyline(points):
    return [seg(points[i], points[i + 1]) for i in range(len(points) - 1)]


def curve(function, x0=0.1, x1=0.9, steps=48):
    return polyline([(x0 + (x1 - x0) * i / steps, function(x0 + (x1 - x0) * i / steps))
                     for i in range(steps + 1)])


def arrow(tail, head, size=0.13):
    angle = math.atan2(head[1] - tail[1], head[0] - tail[0])
    left = (head[0] - size * math.cos(angle - 0.7), head[1] - size * math.sin(angle - 0.7))
    right = (head[0] - size * math.cos(angle + 0.7), head[1] - size * math.sin(angle + 0.7))
    return [seg(tail, head), seg(left, head), seg(right, head)]


def snowflake():
    shapes = []
    for degrees in (90, 30, 150):
        a = math.radians(degrees)
        dx, dy = 0.38 * math.cos(a), 0.38 * math.sin(a)
        shapes.append(seg((0.5 - dx, 0.5 - dy), (0.5 + dx, 0.5 + dy)))
        for sign in (1, -1):
            tip = (0.5 + sign * 0.26 * math.cos(a), 0.5 + sign * 0.26 * math.sin(a))
            for turn in (0.6, -0.6):
                shapes.append(seg(tip, (tip[0] + sign * 0.11 * math.cos(a + turn),
                                        tip[1] + sign * 0.11 * math.sin(a + turn))))
    return shapes


def feedback_loop():
    end = math.radians(320)
    head = (0.5 + 0.3 * math.cos(end), 0.5 + 0.3 * math.sin(end))
    tangent = end + math.pi / 2
    tail = (head[0] - 0.1 * math.cos(tangent), head[1] - 0.1 * math.sin(tangent))
    return [arc((0.5, 0.5), 0.3, 40, 320)] + arrow(tail, head)[1:]


ICONS = {
    "gate": [seg((0.24, 0.16), (0.24, 0.86)), seg((0.76, 0.16), (0.76, 0.86)),
             seg((0.24, 0.34), (0.76, 0.34)), seg((0.24, 0.66), (0.76, 0.66)),
             seg((0.24, 0.66), (0.76, 0.34))],
    "comp": [seg((0.12, 0.5), (0.88, 0.5))] + arrow((0.5, 0.08), (0.5, 0.38)) +
            arrow((0.5, 0.92), (0.5, 0.62)),
    "drive": curve(lambda x: 0.5 - 0.3 * math.tanh(8.0 * math.sin(2 * math.pi * (x - 0.1) / 0.8))),
    "eq": [seg((0.25, 0.14), (0.25, 0.86)), seg((0.5, 0.14), (0.5, 0.86)),
           seg((0.75, 0.14), (0.75, 0.86)), disc((0.25, 0.62), 0.1), disc((0.5, 0.32), 0.1),
           disc((0.75, 0.52), 0.1)],
    "filter": curve(lambda x: 0.78 - 0.56 * math.exp(-((x - 0.5) / 0.14) ** 2)),
    "mod1": curve(lambda x: 0.5 - 0.26 * math.sin(2 * math.pi * 1.5 * (x - 0.1) / 0.8)),
    "mod2": curve(lambda x: 0.5 - 0.22 * math.sin(2 * math.pi * (x - 0.1) / 0.8) *
                  math.sin(math.pi * 3 * (x - 0.1) / 0.8)),
    "pitch": arrow((0.33, 0.86), (0.33, 0.14)) + arrow((0.67, 0.14), (0.67, 0.86)),
    "delay": [disc((0.18, 0.5), 0.12), disc((0.43, 0.5), 0.09), disc((0.64, 0.5), 0.065),
              disc((0.82, 0.5), 0.045)],
    "reverb": [disc((0.2, 0.5), 0.07), arc((0.2, 0.5), 0.22, -50, 50), arc((0.2, 0.5), 0.42, -45, 45),
               arc((0.2, 0.5), 0.62, -38, 38)],
    "acoustic": [ring((0.5, 0.5), 0.3), seg((0.4, 0.08), (0.4, 0.92)), seg((0.5, 0.08), (0.5, 0.92)),
                 seg((0.6, 0.08), (0.6, 0.92))],
    "freeze": snowflake(),
    "boost": [poly([(0.6, 0.06), (0.22, 0.56), (0.47, 0.56), (0.38, 0.94), (0.78, 0.42),
                    (0.53, 0.42), (0.64, 0.06)])],
    "feedback": feedback_loop(),
    "amp": [seg((0.1, 0.24), (0.9, 0.24)), seg((0.9, 0.24), (0.9, 0.8)), seg((0.9, 0.8), (0.1, 0.8)),
            seg((0.1, 0.8), (0.1, 0.24)), seg((0.1, 0.44), (0.9, 0.44)), disc((0.32, 0.34), 0.05),
            disc((0.5, 0.34), 0.05), disc((0.68, 0.34), 0.05), seg((0.24, 0.58), (0.76, 0.58)),
            seg((0.24, 0.68), (0.76, 0.68))],
    "cab": [seg((0.16, 0.08), (0.84, 0.08)), seg((0.84, 0.08), (0.84, 0.92)),
            seg((0.84, 0.92), (0.16, 0.92)), seg((0.16, 0.92), (0.16, 0.08)),
            ring((0.5, 0.3), 0.15), disc((0.5, 0.3), 0.05), ring((0.5, 0.7), 0.15),
            disc((0.5, 0.7), 0.05)],
    "unknown": [ring((0.5, 0.5), 0.32), disc((0.5, 0.5), 0.07)],
}


def segment_distance(p, a, b):
    ax, ay = p[0] - a[0], p[1] - a[1]
    bx, by = b[0] - a[0], b[1] - a[1]
    length = bx * bx + by * by
    t = 0.0 if length == 0 else max(0.0, min(1.0, (ax * bx + ay * by) / length))
    return math.hypot(ax - bx * t, ay - by * t)


def inside_polygon(p, points):
    inside = False
    j = len(points) - 1
    for i, (xi, yi) in enumerate(points):
        xj, yj = points[j]
        if (yi > p[1]) != (yj > p[1]) and p[0] < (xj - xi) * (p[1] - yi) / (yj - yi) + xi:
            inside = not inside
        j = i
    return inside


def covered(p, shapes, half_stroke):
    for shape in shapes:
        kind = shape[0]
        if kind == "seg":
            if segment_distance(p, shape[1], shape[2]) <= half_stroke:
                return True
        elif kind == "ring":
            if abs(math.hypot(p[0] - shape[1][0], p[1] - shape[1][1]) - shape[2]) <= half_stroke:
                return True
        elif kind == "disc":
            if math.hypot(p[0] - shape[1][0], p[1] - shape[1][1]) <= shape[2]:
                return True
        elif kind == "poly":
            if inside_polygon(p, shape[1]):
                return True
        elif kind == "arc":
            (cx, cy), radius, start, end = shape[1], shape[2], shape[3], shape[4]
            angle = math.atan2(p[1] - cy, p[0] - cx)
            if angle < start:
                angle += 2 * math.pi
            if start <= angle <= end and abs(math.hypot(p[0] - cx, p[1] - cy) - radius) <= half_stroke:
                return True
            for edge in (start, end):
                if math.hypot(p[0] - cx - radius * math.cos(edge),
                              p[1] - cy - radius * math.sin(edge)) <= half_stroke:
                    return True
    return False


def render(shapes, size):
    # Keep strokes at least 2 px wide on the small icons.
    half_stroke = max(STROKE, 2.2 / size) / 2
    pixels = []
    for y in range(size):
        for x in range(size):
            hits = 0
            for sy in range(SUPERSAMPLE):
                for sx in range(SUPERSAMPLE):
                    p = ((x + (sx + 0.5) / SUPERSAMPLE) / size, (y + (sy + 0.5) / SUPERSAMPLE) / size)
                    hits += covered(p, shapes, half_stroke)
            pixels.append(round(255 * hits / (SUPERSAMPLE * SUPERSAMPLE)))
    return pixels


BY_CATEGORY = {1: "gate", 2: "comp", 3: "drive", 4: "eq", 5: "filter", 6: "mod1", 7: "mod2", 8: "pitch", 9: "delay",
               10: "reverb", 11: "acoustic", 12: "freeze", 13: "boost", 14: "feedback", 15: "unknown", 0: "amp", 16: "cab"}
SMALL = 28                               # for the two paths of the chain view, which are half as high


def main():
    out = pathlib.Path(__file__).resolve().parent.parent / "firmware/main/fx_icons.c"
    text = """/*
 Copyright (C) 2026  buzzyc (fork of TonexOneController by Greg Smith)

 Licensed under the Apache License, Version 2.0 (the "License");
 you may not use this file except in compliance with the License.
 You may obtain a copy of the License at

 http://www.apache.org/licenses/LICENSE-2.0

 Unless required by applicable law or agreed to in writing, software
 distributed under the License is distributed on an "AS IS" BASIS,
 WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 See the License for the specific language governing permissions and
 limitations under the License.
*/
// Drawn by tools/make_icons.py, which says where they come from. Do not edit.
#include "lvgl.h"

"""
    for size, tail in (SIZE, "px"), (SMALL, "small"):
        for name in BY_CATEGORY.values():
            px = render(ICONS[name], size)
            rows = "\n".join("    " + ",".join(str(v) for v in px[i:i + size]) + "," for i in range(0, len(px), size))
            text += f"static const uint8_t {name}_{tail}[] = {{\n{rows}\n}};\n"
    text += "\n#define ICON(d, size) { .header = { .cf = LV_IMG_CF_ALPHA_8BIT, .w = size, .h = size }, .data_size = sizeof(d), .data = d }\n"
    for array, size, tail in ("FX_ICON", SIZE, "px"), ("FX_ICON_SMALL", SMALL, "small"):
        text += f"const lv_img_dsc_t {array}[17] = {{       // by category, 0 = an amp, 16 = a cab\n"
        text += "".join(f"    [{c}] = ICON({name}_{tail}, {size}),\n" for c, name in sorted(BY_CATEGORY.items())) + "};\n"
    out.write_text(text, encoding="utf-8", newline="\n")
    print(f"{out.name}: {len(BY_CATEGORY)} icons")


if __name__ == "__main__":
    main()
