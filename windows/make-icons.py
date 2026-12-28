#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Draws the Windows icons (*.ico). Needs rsvg-convert; run it only after changing a drawing here."""
import os
import struct
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))

# A battery with a mark for the limit, on a 16 x 16 grid so that it stays sharp at the size of the taskbar.
BATTERY = ('<g fill="none" stroke="{line}" stroke-width="1.2" stroke-linecap="round">'
           '<rect x="1.1" y="4.600" width="12" height="6.800" rx="1.900"/><path d="M15 7v2"/></g>'
           '<rect x="2.800" y="6.300" width="5.800" height="3.400" rx=".7" fill="{fill}"/>'
           '<path d="M10.500 2.500v11" stroke="{mark}" stroke-width="1.3" stroke-linecap="round"/>')


def svg(body):
    return f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16">{body}</svg>'


def symbol(color):
    return svg(BATTERY.format(line=color, fill=color, mark=color))


APP = svg('<defs><linearGradient id="g" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#2fc3a5"/>'
          '<stop offset="1" stop-color="#0d6f8a"/></linearGradient></defs>'
          '<rect x=".5" y=".5" width="15" height="15" rx="3.600" fill="url(#g)"/>'
          '<g transform="translate(8 8) scale(.76) translate(-8 -8)">'
          + BATTERY.format(line='#ffffff', fill='#ffffff', mark='#ffe08a') + '</g>')

SMALL = (16, 20, 24, 28, 32, 40, 48, 64)
ICONS = {'app.ico': (APP, SMALL + (128, 256)), 'white.ico': (symbol('#ffffff'), SMALL),
         'black.ico': (symbol('#1b1b1b'), SMALL)}

for name, (drawing, sizes) in ICONS.items():
    pictures = [subprocess.run(['rsvg-convert', '-w', str(n), '-h', str(n)], input=drawing.encode(),
                               stdout=subprocess.PIPE, check=True).stdout for n in sizes]
    at = 6 + 16 * len(sizes)
    out = struct.pack('<HHH', 0, 1, len(sizes))
    for n, data in zip(sizes, pictures):
        out += struct.pack('<BBBBHHII', n % 256, n % 256, 0, 0, 1, 32, len(data), at)
        at += len(data)
    with open(os.path.join(HERE, name), 'wb') as f:
        f.write(out + b''.join(pictures))
    print(name, at, 'bytes')
