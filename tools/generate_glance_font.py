#!/usr/bin/env python3
"""Create the reproducible 17 px, Medium Glance bitmap subset from Noto Sans SC."""
import pathlib
import re
import subprocess
import sys
import tempfile

from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont

root = pathlib.Path(__file__).resolve().parents[1]
chars = set(chr(i) for i in range(32, 127))
for lead in range(0xB0, 0xD8):
    for trail in range(0xA1, 0xFF):
        try:
            chars.add(bytes([lead, trail]).decode('gb2312'))
        except UnicodeDecodeError:
            pass
chars.update('，。？！、：；（）「」【】《》…·—□％')
# Extra surname and name glyphs frequently encountered in contact display names.
# Keep reported missing characters here even when they never occur in UI literals.
chars.update('晏邝邰仉佴佘佟郗郄郜郇缪阚鄢鄞鄯蔺逯蒯宓芮茆乜亓禚甯昉昕晗暄珩琰瑾璟钰祎旻彧翾翀')
for path in root.glob('main/glance*.c'):
    chars.update(re.findall(r'[^\x00-\x7f]', path.read_text()))
points = sorted(map(ord, chars))
ranges = []
for n in points:
    if ranges and n == ranges[-1][1] + 1:
        ranges[-1][1] = n
    else:
        ranges.append([n, n])
with tempfile.TemporaryDirectory(prefix='glance-font-') as scratch:
    face = pathlib.Path(scratch) / 'NotoSansSC-Medium.ttf'
    with TTFont(sys.argv[1]) as variable:
        options = subset.Options()
        options.layout_features = []
        subsetter = subset.Subsetter(options=options)
        subsetter.populate(unicodes=points)
        subsetter.subset(variable)
        instantiateVariableFont(variable, {'wght': 500}, inplace=True)
        variable.save(face)
    subprocess.run(['npx', '--yes', 'lv_font_conv@1.5.3', '--font', str(face),
                    '--range', ','.join(f'{a}-{b}' for a, b in ranges), '--size', '17', '--bpp', '4',
                    '--format', 'lvgl', '--no-kerning', '--lv-include', 'lvgl.h',
                    '--lv-font-name', 'glance_font', '--output', str(root / 'assets/fonts/glance_font.c')],
                   check=True)
font = root / 'assets/fonts/glance_font.c'
text = font.read_text()
# Remove the generated command line (contains a machine-local input path).
font.write_text(re.sub(r'^ \* Opts:.*\n', '', text, flags=re.M).rstrip() + '\n')
