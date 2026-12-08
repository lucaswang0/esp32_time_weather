#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
背景 PNG → RGB565 PROGMEM 头文件

与 include/bg1.h 的生成规则一致：
  - 不透明像素：((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
  - alpha < 128：0x0001（透明色）
  - 每行输出图片宽度个像素值，CRLF 换行

用法:
  python tools/bg_png_to_header.py
  python tools/bg_png_to_header.py tools/bg1.png -o include/bg1.h
"""

import argparse
import os
import re
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def png_to_header(png_path, header_path, var_name=None):
    img = Image.open(png_path).convert('RGBA')
    width, height = img.size
    px = img.load()

    if var_name is None:
        var_name = os.path.splitext(os.path.basename(png_path))[0]
        var_name = re.sub(r'[^0-9a-zA-Z_]', '_', var_name)
        if re.match(r'^\d', var_name):
            var_name = '_' + var_name

    values = []
    for y in range(height):
        for x in range(width):
            r, g, b, a = px[x, y]
            if a < 128:
                values.append(0x0001)
            else:
                values.append(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3))

    rows = []
    for y in range(height):
        row = values[y * width:(y + 1) * width]
        rows.append(', '.join(f'0x{v:04X}' for v in row))

    text = (
        f'#define WEATHER_HEIGHT {height}\r\n'
        f'#define WEATHER_WIDTH {width}\r\n'
        '\r\n'
        f'// array size is {len(values) * 2}\r\n'
        f'static const uint16_t {var_name}[] PROGMEM  = {{\r\n'
        + ', \r\n'.join('  ' + row for row in rows) +
        '\r\n};'
    )

    with open(header_path, 'w', encoding='ascii', newline='') as f:
        f.write(text)

    return width, height, len(values)


def main():
    parser = argparse.ArgumentParser(description='背景 PNG 转 RGB565 PROGMEM 头文件')
    parser.add_argument('input', nargs='?', default=os.path.join(ROOT, 'tools', 'bg1.png'),
                        help='输入 PNG（默认 tools/bg1.png）')
    parser.add_argument('-o', '--output', default=None,
                        help='输出头文件（默认 include/<名字>.h）')
    parser.add_argument('-n', '--name', default=None,
                        help='C 数组名（默认取 PNG 文件名）')
    args = parser.parse_args()

    var_name = args.name or os.path.splitext(os.path.basename(args.input))[0]
    output = args.output or os.path.join(ROOT, 'include', var_name + '.h')

    width, height, count = png_to_header(args.input, output, args.name)
    size_kb = os.path.getsize(output) / 1024

    print(f'✅ {args.input} -> {output}')
    print(f'   {width}×{height}, {count} 像素, {size_kb:.1f} KB')
    print('   重新编译: pio run')


if __name__ == '__main__':
    main()
