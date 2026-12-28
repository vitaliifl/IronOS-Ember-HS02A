#!/usr/bin/env python3
"""Contact sheets of the captured frames: sheet.py <prefix> <out.png> [scale] [columns]"""
import sys, glob
from pathlib import Path
from PIL import Image
pre, out = sys.argv[1:3]; k = int(sys.argv[3]) if len(sys.argv) > 3 else 2; n = int(sys.argv[4]) if len(sys.argv) > 4 else 5
fs = sorted(glob.glob(str(Path(__file__).parent / "out" / f"{pre}*.ppm")))
w, h, g = 160*k, 80*k, 6*k
im = Image.new("RGB", (n*(w+g)+g, -(-len(fs)//n)*(h+g)+g), (205, 209, 214))
for i, f in enumerate(fs):
    im.paste(Image.open(f).resize((w, h), Image.NEAREST), (g+i%n*(w+g), g+i//n*(h+g)))
im.save(out)
