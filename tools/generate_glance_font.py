#!/usr/bin/env python3
"""Generate or check the 17 px, Medium Glance bitmap font from Noto Sans SC."""
import argparse
import pathlib
import re
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
FONT = ROOT / 'assets/fonts/glance_font.c'
EXTRAS = ('，。？！、：；（）「」【】《》…·—□％'
          '晏邝邰仉佴佘佟郗郄郜郇缪阚鄢鄞鄯蔺逯蒯宓芮茆乜亓禚甯昉昕晗暄珩琰瑾璟钰祎旻彧翾翀'
          '喆镕龍臺灣廣東陳謝')


def required_chars():
    chars = set(map(chr, range(32, 127)))
    # GB2312 level 1 + level 2: include all 6,763 Han characters, not just
    # the frequent level-1 characters. For example, 哔 is in level 2.
    for lead in range(0xB0, 0xF8):
        for trail in range(0xA1, 0xFF):
            try:
                chars.add(bytes([lead, trail]).decode('gb2312'))
            except UnicodeDecodeError:
                pass
    chars.update(EXTRAS)
    return chars


def generate(input_font):
    from fontTools import subset
    from fontTools.ttLib import TTFont
    from fontTools.varLib.instancer import instantiateVariableFont

    chars = required_chars()
    for path in ROOT.glob('main/glance*.c'):
        chars.update(re.findall(r'[^\x00-\x7f]', path.read_text(encoding='utf-8')))
    points = sorted(map(ord, chars))
    ranges = []
    for point in points:
        if ranges and point == ranges[-1][1] + 1:
            ranges[-1][1] = point
        else:
            ranges.append([point, point])
    with tempfile.TemporaryDirectory(prefix='glance-font-') as scratch:
        face = pathlib.Path(scratch) / 'NotoSansSC-Medium.ttf'
        output = pathlib.Path(scratch) / FONT.name
        with TTFont(input_font) as variable:
            missing = set(points).difference(variable.getBestCmap())
            if missing:
                raise ValueError('Missing source glyphs: ' + ''.join(map(chr, sorted(missing))))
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
                        '--lv-font-name', 'glance_font', '--output', str(output)], check=True)
        # Strip temporary paths while preserving the generated tables.
        text = re.sub(r'^ \* Opts:.*\n', '', output.read_text(encoding='utf-8'), flags=re.M).rstrip() + '\n'
        check(text)
        FONT.write_text(text, encoding='utf-8')


def check(text):
    from check_glyphs import font_codepoints

    points = font_codepoints(text, str(FONT.relative_to(ROOT))) or set()
    missing = set(map(ord, required_chars())) - points
    if missing:
        sample = ''.join(map(chr, sorted(missing)[:16]))
        raise ValueError(f'Glance dynamic font missing {len(missing)} required glyphs: {sample}')
    # The compact LVGL bitmap descriptors have a 20-bit bitmap offset.
    offsets = re.findall(r'\.bitmap_index\s*=\s*(\d+)', text)
    if not offsets or int(offsets[-1]) >= 1 << 20:
        raise ValueError('Glance bitmap exceeds compact LVGL font descriptor capacity')
    print(f'Glance dynamic font: PASS ({len(points)} code points, including all GB2312 Han characters)')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('input_font', nargs='?', type=pathlib.Path)
    mode.add_argument('--check', action='store_true')
    args = parser.parse_args()
    if args.check:
        check(FONT.read_text(encoding='utf-8'))
    else:
        generate(args.input_font)
