#!/usr/bin/env python3
"""把 tools/icons_png/*.png 转成 RGB565 + 1bpp 透明掩码的 .bin，输出到 data/。

格式（小端）：
  uint16 width, uint16 height
  每行：width*2 字节 RGB565（小端） + ceil(width/8) 字节掩码（高位在前，1=不透明）

PNG 原图放在 tools/icons_png 而不是 data/，避免上传 LittleFS 时同时占用两份空间。
"""
from pathlib import Path
import struct

from PIL import Image

SRC_DIR = Path(__file__).resolve().parent / "icons_png"
OUT_DIR = Path(__file__).resolve().parent.parent / "data"


def convert(png_path: Path, out_path: Path) -> int:
    img = Image.open(png_path).convert("RGBA")
    w, h = img.size
    pixels = img.load()
    mask_bytes = (w + 7) // 8

    out = bytearray(struct.pack("<HH", w, h))
    for y in range(h):
        row = bytearray()
        mask = bytearray(mask_bytes)
        for x in range(w):
            r, g, b, a = pixels[x, y]
            rgb565 = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
            row += struct.pack("<H", rgb565)
            if a >= 128:
                mask[x >> 3] |= 0x80 >> (x & 7)
        out += row + mask

    out_path.write_bytes(out)
    print(f"{png_path.name} -> {out_path.name} ({w}x{h}, {len(out)} B)")
    return len(out)


def main() -> None:
    total = 0
    files = sorted(SRC_DIR.glob("*.png"))
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    for png in files:
        total += convert(png, OUT_DIR / (png.stem + ".bin"))
    print(f"done: {len(files)} files, {total} B")


if __name__ == "__main__":
    main()
