#!/usr/bin/env python3
"""
Combine Korean font files into a single binary for the 'font' partition.

Layout:
  offset 0  : magic     'KORF' (4 bytes)
  offset 4  : size18    uint32 LE
  offset 8  : size28    uint32 LE
  offset 12 : reserved  uint32 (0)
  offset 16 : font18 data
  offset 16 + size18 : font28 data
"""
import struct
import sys
import os

def main():
    if len(sys.argv) != 4:
        print("Usage: make_font_bin.py <font18.bin> <font28.bin> <output.bin>")
        sys.exit(1)

    f18_path, f28_path, out_path = sys.argv[1], sys.argv[2], sys.argv[3]

    with open(f18_path, 'rb') as f:
        font18 = f.read()
    with open(f28_path, 'rb') as f:
        font28 = f.read()

    header = struct.pack('<4sIII', b'KORF', len(font18), len(font28), 0)

    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, 'wb') as f:
        f.write(header)
        f.write(font18)
        f.write(font28)

    total = len(header) + len(font18) + len(font28)
    print(f"Combined font.bin: {total} bytes "
          f"(18px={len(font18)}, 28px={len(font28)})")

if __name__ == '__main__':
    main()
