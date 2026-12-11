#!/usr/bin/env python3
"""Generate monochrome XBM glyphs for the openbox titlebar buttons.

openbox draws a titlebar button only when the theme names an image for it.
The old MuskOS theme only set background colours, so the close / minimise /
maximise buttons were invisible and could not be clicked.  These tiny bitmaps
are copied into the theme directory by musk-apply-theme.
"""
import os

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, 'ui2', 'usr', 'share', 'muskos', 'openbox-buttons')

GLYPHS = {
    'close': [
        "..............",
        "..............",
        "...XX....XX...",
        "...XX....XX...",
        "....XX..XX....",
        ".....XXXX.....",
        "......XX......",
        "......XX......",
        ".....XXXX.....",
        "....XX..XX....",
        "...XX....XX...",
        "...XX....XX...",
        "..............",
        "..............",
    ],
    'iconify': [
        "..............",
        "..............",
        "..............",
        "..............",
        "..............",
        "..............",
        "..............",
        "..............",
        "..............",
        "....XXXXXX....",
        "....XXXXXX....",
        "..............",
        "..............",
        "..............",
    ],
    'max': [
        "..............",
        "..............",
        "...XXXXXXXX...",
        "...X......X...",
        "...X......X...",
        "...X......X...",
        "...X......X...",
        "...X......X...",
        "...X......X...",
        "...X......X...",
        "...XXXXXXXX...",
        "..............",
        "..............",
        "..............",
    ],
    'max_toggled': [
        "..............",
        "..............",
        ".....XXXXXX...",
        ".....X....X...",
        "...XXXXXX.X...",
        "...X....X.X...",
        "...X....XXX...",
        "...X....X.....",
        "...XXXXXX.....",
        "..............",
        "..............",
        "..............",
        "..............",
        "..............",
    ],
}


def to_xbm(name, rows):
    height = len(rows)
    width = len(rows[0])
    stride = (width + 7) // 8
    data = []
    for row in rows:
        bits = [1 if ch == 'X' else 0 for ch in row]
        for byte in range(stride):
            value = 0
            for bit in range(8):
                idx = byte * 8 + bit
                if idx < width and bits[idx]:
                    value |= 1 << bit
            data.append(value)
    lines = []
    lines.append('#define %s_width %d' % (name, width))
    lines.append('#define %s_height %d' % (name, height))
    lines.append('static unsigned char %s_bits[] = {' % name)
    for i in range(0, len(data), 12):
        chunk = data[i:i + 12]
        lines.append('   ' + ','.join('0x%02x' % v for v in chunk) + ',')
    lines.append('};')
    return '\n'.join(lines) + '\n'


def main():
    os.makedirs(OUT, exist_ok=True)
    for name, rows in GLYPHS.items():
        text = to_xbm(name, rows)
        path = os.path.join(OUT, name + '.xbm')
        with open(path, 'w', newline='\n') as f:
            f.write(text)
        print('wrote', path)


if __name__ == '__main__':
    main()
