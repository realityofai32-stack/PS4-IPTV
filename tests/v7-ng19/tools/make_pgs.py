#!/usr/bin/env python3
"""NG19: real Blu-ray (PGS / HDMV) picture subtitles for tests, rendered from text.

Writes a .sup stream (the format FFmpeg's `sup` demuxer reads and Matroska carries as S_HDMV/PGS): each event is an
epoch start with one window, one palette (YCbCr BT.709 + alpha, up to 255 colours from the antialiased picture) and
one RLE object, then an empty composition at its end time. The pictures are drawn with Pillow from the repository's
subtitle font, like authored subtitles: letters with an outline and soft edges, optionally on a see-through box.

usage: make_pgs.py <out.sup> <width> <height> <events.json> [--dts-zero]
--dts-zero: every segment's decoding time 0, as many Blu-ray extraction tools write it
events.json: [{"start": 1.0, "end": 3.0, "text": "...", "fill": "#ffffff", "outline": "#000000",
               "box": "#00000080" (optional), "size": 54, "y": 0.86 (centre of the text, share of the height)}, ...]
An event may instead list "parts" (up to 2, each with the keys above except start / end): one composition with one
object and window per part and a shared palette, like a Blu-ray showing a sign at the top and dialogue at the bottom.
"""

import json
import struct
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

FONT = Path(__file__).resolve().parents[3] / "third_party/fonts-subtitles/V7Subtitles.ttf"


def rgba(text):
    text = text.lstrip("#")
    if len(text) == 6:
        text += "ff"
    return tuple(int(text[i:i + 2], 16) for i in range(0, 8, 2))


def render(event, width, height):
    """one part's picture on a transparent frame and its visible box"""
    size = int(event.get("size", round(height * 0.05)))
    font = ImageFont.truetype(str(FONT), size)
    stroke = max(2, size // 14)
    layer = Image.new("RGBA", (width, height), (0, 0, 0, 0))
    draw = ImageDraw.Draw(layer)
    lines = event["text"].split("\n")
    boxes = [draw.textbbox((0, 0), line, font=font, stroke_width=stroke) for line in lines]
    line_h = max(b[3] - b[1] for b in boxes) + size // 6
    total_h = line_h * len(lines)
    cy = int(event.get("y", 0.86) * height)
    top = cy - total_h // 2
    if "box" in event:
        widest = max(b[2] - b[0] for b in boxes)
        pad = size // 3
        draw.rectangle([(width - widest) // 2 - pad, top - pad, (width + widest) // 2 + pad, top + total_h + pad],
                       fill=rgba(event["box"]))
    for i, (line, box) in enumerate(zip(lines, boxes)):
        x = (width - (box[2] - box[0])) // 2 - box[0]
        y = top + i * line_h - box[1]
        if "box" in event:
            overlay = Image.new("RGBA", layer.size, (0, 0, 0, 0))
            ImageDraw.Draw(overlay).text((x, y), line, font=font, fill=rgba(event["fill"]),
                                         stroke_width=stroke if event.get("outline") else 0,
                                         stroke_fill=rgba(event.get("outline", "#000000")))
            layer = Image.alpha_composite(layer, overlay)
            draw = ImageDraw.Draw(layer)
        else:
            draw.text((x, y), line, font=font, fill=rgba(event["fill"]), stroke_width=stroke,
                      stroke_fill=rgba(event.get("outline", "#000000")))
    bbox = layer.getbbox()
    if bbox is None:
        raise SystemExit("an event draws nothing")
    x0, y0, x1, y1 = bbox
    return layer, (max(0, x0 - 2), max(0, y0 - 2), min(width, x1 + 2), min(height, y1 + 2))


def to_ycbcr(r, g, b):
    """BT.709 limited range, as FFmpeg's PGS decoder reads HD palettes"""
    y = 16 + (0.2126 * r + 0.7152 * g + 0.0722 * b) * 219 / 255
    cb = 128 + (-0.1146 * r - 0.3854 * g + 0.5 * b) * 224 / 255
    cr = 128 + (0.5 * r - 0.4542 * g - 0.0458 * b) * 224 / 255
    return [max(16, min(235, round(y))), max(16, min(240, round(cr))), max(16, min(240, round(cb)))]


def palette_picture(img):
    """index 0 = transparent, 1..255 = the picture's colours"""
    q = img.quantize(colors=255, method=Image.Quantize.FASTOCTREE)
    pal = q.getpalette("RGBA") or []
    entries = [tuple(pal[i:i + 4]) for i in range(0, len(pal), 4)]
    src = q.tobytes()
    alpha = img.getchannel("A").tobytes()
    out = bytes(0 if a == 0 else min(254, i) + 1 for i, a in zip(src, alpha))
    return entries[:255], out


def rle(indexes, w, h):
    data = bytearray()
    for y in range(h):
        row = indexes[y * w:(y + 1) * w]
        x = 0
        while x < w:
            c = row[x]
            n = 1
            while x + n < w and row[x + n] == c and n < 16383:
                n += 1
            if c != 0 and n < 3:
                data += bytes([c]) * n
            elif c == 0:
                data += bytes([0, n]) if n < 64 else bytes([0, 0x40 | (n >> 8), n & 0xFF])
            else:
                data += bytes([0, 0x80 | n, c]) if n < 64 else bytes([0, 0xC0 | (n >> 8), n & 0xFF, c])
            x += n
        data += b"\0\0"
    return bytes(data)


DTS_ZERO = "--dts-zero" in sys.argv


def segment(kind, pts, body):
    t = int(round(pts * 90000)) & 0xFFFFFFFF
    return b"PG" + struct.pack(">IIBH", t, 0 if DTS_ZERO else t, kind, len(body)) + body


def main():
    out, width, height, events_path = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4]
    events = json.loads(Path(events_path).read_text(encoding="utf-8"))
    stream = bytearray()
    for number, ev in enumerate(events):
        parts = ev.get("parts", [ev])
        if not 1 <= len(parts) <= 2:
            raise SystemExit("an event has 1 or 2 parts")
        frame = Image.new("RGBA", (width, height), (0, 0, 0, 0))
        boxes = []
        for part in parts:
            layer, box = render(part, width, height)
            frame = Image.alpha_composite(frame, layer)
            boxes.append(box)
        ux0, uy0 = min(b[0] for b in boxes), min(b[1] for b in boxes)
        ux1, uy1 = max(b[2] for b in boxes), max(b[3] for b in boxes)
        union = frame.crop((ux0, uy0, ux1, uy1))
        entries, idx = palette_picture(union)
        uw = ux1 - ux0
        comp = number * 2
        pcs = struct.pack(">HHBHBBBB", width, height, 0x10, comp, 0x80, 0, 0, len(parts))
        wds = struct.pack(">B", len(parts))
        objects = b""
        for k, (x0, y0, x1, y1) in enumerate(boxes):
            w, h = x1 - x0, y1 - y0
            pcs += struct.pack(">HBBHH", k, k, 0, x0, y0)
            wds += struct.pack(">BHHHH", k, x0, y0, w, h)
            rows = [idx[(y - uy0) * uw + (x0 - ux0):(y - uy0) * uw + (x1 - ux0)] for y in range(y0, y1)]
            data = rle(b"".join(rows), w, h)
            ods = struct.pack(">HBB", k, 0, 0xC0) + struct.pack(">I", len(data) + 4)[1:] + struct.pack(">HH", w, h) + data
            if len(ods) > 0xFFFF:
                raise SystemExit("object too large for one segment")
            objects += ods
        pds = bytearray(struct.pack(">BB", 0, 0))
        pds += bytes([0, 16, 128, 128, 0])   # 0: transparent
        for i, (r, g, b, a) in enumerate(entries):
            yy, cr, cb = to_ycbcr(r, g, b)
            pds += bytes([i + 1, yy, cr, cb, a])
        start = ev["start"]
        stream += segment(0x16, start, pcs) + segment(0x17, start, wds) + segment(0x14, start, bytes(pds))
        pos = 0
        while pos < len(objects):   # one ODS per object
            k_len = 4 + 3 + int.from_bytes(objects[pos + 4:pos + 7], "big")
            stream += segment(0x15, start, objects[pos:pos + k_len])
            pos += k_len
        stream += segment(0x80, start, b"")
        clear = struct.pack(">HHBHBBBB", width, height, 0x10, comp + 1, 0x00, 0, 0, 0)
        stream += segment(0x16, ev["end"], clear) + segment(0x17, ev["end"], wds) + segment(0x80, ev["end"], b"")
    Path(out).write_bytes(stream)
    print(f"{out}: {len(events)} events, {len(stream)} bytes")


if __name__ == "__main__":
    main()
