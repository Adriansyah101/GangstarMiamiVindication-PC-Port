import struct
import sys
import zlib

from PIL import Image

BAND_TOP, BAND_ROWS = 110, 236
OUT_W = 1024

def raw_deflate(data):
    c = zlib.compressobj(9, zlib.DEFLATED, -15)
    return c.compress(data) + c.flush()

def main():
    if len(sys.argv) != 3:
        sys.exit("usage: python embed_art.py <art.webp> <out.bin>")
    src, out = sys.argv[1], sys.argv[2]
    im = Image.open(src).convert("RGB")
    w, h = im.size
    top = min(BAND_TOP * h // 866, h - 1)
    rows = max(1, min(BAND_ROWS * h // 866, h - top))
    band = im.crop((0, top, w, top + rows))
    out_h = max(1, round(rows * OUT_W / w))
    raw = band.resize((OUT_W, out_h), Image.LANCZOS).tobytes()
    stride = OUT_W * 3
    filtered = bytearray(raw)
    for y in range(out_h):
        row = y * stride
        for i in range(stride - 1, 2, -1):
            filtered[row + i] = (raw[row + i] - raw[row + i - 3]) & 255
    blob = b"GMVA" + struct.pack("<HH", OUT_W, out_h) + raw_deflate(bytes(filtered))
    with open(out, "wb") as f:
        f.write(blob)
    print(f"{out}: {OUT_W}x{out_h}, {len(blob)} bytes")

if __name__ == "__main__":
    main()
