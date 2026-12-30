#!/usr/bin/env python3
"""Draws logami.ico, logami.png, and logami.icns: a folded crane on a page of a log. It needs Pillow. The files are in git, so a build does not start this."""
import os
from PIL import Image, ImageDraw
S = 1024
im = Image.new('RGBA', (S, S)); d = ImageDraw.Draw(im)
d.rounded_rectangle((40, 40, 984, 984), 190, fill='#1f3a5f')
def poly(c, *p): d.polygon([(x * 10.24, y * 10.24) for x, y in p], fill=c)
for y, a, b in ((71, 18, 44), (78, 18, 60), (85, 18, 36)):          # the lines of the log
    d.rounded_rectangle((a * 10.24, y * 10.24, b * 10.24, (y + 3.4) * 10.24), 17, fill='#5d83b3')
poly('#dfe9f5', (14, 15), (50, 47), (37, 60))                       # wing at the back
poly('#b7cbe3', (14, 15), (37, 60), (26, 45))
poly('#ffffff', (87, 13), (45, 46), (55, 66))                       # wing at the front
poly('#c9d8ea', (87, 13), (55, 66), (74, 44))
poly('#f2a33a', (45, 46), (37, 60), (55, 66))                       # body
poly('#d98a1f', (37, 60), (55, 66), (46, 72))
poly('#f7bd6b', (37, 60), (20, 48), (30, 52), (45, 50))             # neck and head
poly('#e2574c', (20, 48), (10, 57), (25, 51))
poly('#f7bd6b', (55, 66), (88, 57), (50, 56))                       # tail
im.save(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'logami.ico'), sizes=[(n, n) for n in (16, 20, 24, 32, 40, 48, 64, 128, 256)])
im.resize((256, 256), Image.LANCZOS).save(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'logami.png'), optimize=True)      # for the GTK program
im.save(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'logami.icns'))      # for macOS
