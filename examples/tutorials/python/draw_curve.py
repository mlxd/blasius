# SPDX-License-Identifier: Apache-2.0
"""Draw the picture of the tutorials as an SVG file: python draw_curve.py smooth-curve.svg

The points, the weights and the factor come from smooth_curve.py. The curve goes on past the last
point, where the error bars open up.
"""

import sys
from pathlib import Path

import blasius.dropin  # first, before NumPy and SciPy

import numpy as np
from scipy.linalg import solve_triangular

from smooth_curve import L, alpha, kernel, x, y

WIDTH, HEIGHT = 720, 380
LEFT, RIGHT, TOP, BOTTOM = 44, 16, 44, 34
X_END, Y_END = 12.5, 2.2


def across(value):
    return LEFT + value / X_END * (WIDTH - LEFT - RIGHT)


def down(value):
    return TOP + (Y_END - value) / (2 * Y_END) * (HEIGHT - TOP - BOTTOM)


def path(xs, ys):
    return "M" + "L".join(f"{across(a):.1f} {down(b):.1f}" for a, b in zip(xs, ys))


def text(a, b, words, kind="", anchor="start"):
    return f'<text x="{a:.1f}" y="{b:.1f}" class="{kind}" text-anchor="{anchor}">{words}</text>'


def picture():
    at = np.linspace(0, X_END, 251)
    Ks = kernel(at, x)
    mean = Ks @ alpha
    V = solve_triangular(L, Ks.T, lower=True)
    error = 2 * np.sqrt(1 - np.sum(V**2, axis=0))

    band = path(np.concatenate([at, at[::-1]]), np.concatenate([mean + error, (mean - error)[::-1]])) + "Z"
    dots = "".join(f"M{across(a):.1f} {down(b):.1f}h0" for a, b in zip(x, y))
    lines = "".join(f"M{LEFT} {down(v):.1f}H{WIDTH - RIGHT}" for v in (-2, -1, 0, 1, 2))
    end = across(10)

    parts = [
        # The colours follow the reader's light or dark mode. The background belongs to the picture,
        # so that the text stays legible on any page.
        '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 %d %d" width="%d" height="%d" role="img" '
        'aria-labelledby="title">' % (WIDTH, HEIGHT, WIDTH, HEIGHT),
        "<!-- SPDX" "-License-Identifier: Apache-2.0 -->",
        "<!-- Drawn by examples/tutorials/python/draw_curve.py -->",
        '<title id="title">A smooth curve through 400 noisy points, with error bars that open up where the '
        "points end</title>",
        "<style>",
        "svg{--page:#fff;--ink:#1a1a1a;--quiet:#6a6a6a;--grid:#e4e4e4;--curve:#257de0}",
        "@media(prefers-color-scheme:dark){svg{--page:#1a1a1a;--ink:#efefef;--quiet:#9c9c9c;--grid:#3a3a3a;"
        "--curve:#338ced}}",
        "text{font:14px system-ui,sans-serif;fill:var(--ink)}.quiet{fill:var(--quiet);font-size:12px}",
        "path{fill:none;stroke-linecap:round;stroke-linejoin:round}",
        "</style>",
        '<rect width="100%" height="100%" rx="6" style="fill:var(--page)"/>',
        f'<path d="{lines}" style="stroke:var(--grid)"/>',
        f'<path d="{band}" style="fill:var(--curve);fill-opacity:.25"/>',
        f'<path d="{dots}" style="stroke:var(--quiet);stroke-width:3.5"/>',
        f'<path d="{path(at, mean)}" style="stroke:var(--curve);stroke-width:2.5"/>',
        f'<path d="M{end:.1f} {TOP}V{HEIGHT - BOTTOM}" style="stroke:var(--quiet);stroke-dasharray:2 5"/>',
        *(text(LEFT - 8, down(v) + 4, f"{v}".replace("-", "\u2212"), "quiet", "end") for v in (-2, -1, 0, 1, 2)),
        *(text(across(v), HEIGHT - 12, v, "quiet", "middle") for v in range(0, 13, 2)),
        f'<path d="M{LEFT} 22h0" style="stroke:var(--quiet);stroke-width:7"/>',
        text(LEFT + 10, 27, "noisy points"),
        f'<path d="M{LEFT + 122} 22h22" style="stroke:var(--curve);stroke-width:2.5"/>',
        text(LEFT + 152, 27, "the curve we find"),
        f'<path d="M{LEFT + 288} 22h22" style="stroke:var(--curve);stroke-width:12;stroke-linecap:butt;'
        'stroke-opacity:.25"/>',
        text(LEFT + 318, 27, "its error bars"),
        text(end - 10, down(-2) - 8, "the points end here", "quiet", "end"),
        "</svg>",
    ]
    return "\n".join(parts) + "\n"


if __name__ == "__main__":
    Path(sys.argv[1]).write_text(picture(), encoding="utf-8")
