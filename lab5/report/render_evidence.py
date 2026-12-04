"""Render readable excerpts of saved logs; these are not terminal screenshots.

Run from any directory with Python 3 and Pillow installed.
"""
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parent


def panel(name, title, source, lines):
    candidates = [Path('C:/Windows/Fonts/consola.ttf'),
                  Path('/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf')]
    font_path = next((p for p in candidates if p.exists()), None)
    font = ImageFont.truetype(str(font_path), 22) if font_path else ImageFont.load_default()
    rows = [title, 'Source: ' + source, 'Saved log excerpt (not a terminal screenshot)', ''] + lines
    width = max(1100, int(max(font.getlength(row) for row in rows)) + 70)
    img = Image.new('RGB', (width, 40 + 32 * len(rows)), '#101827')
    draw = ImageDraw.Draw(img)
    for i, row in enumerate(rows):
        color = '#93c5fd' if i < 3 else '#d1fae5' if 'PASS' in row or '130/130' in row else '#e5e7eb'
        draw.text((32, 20 + 32 * i), row, font=font, fill=color)
    img.save(ROOT / 'images' / name)


def read(name):
    return (ROOT / 'evidence' / name).read_text(encoding='utf8', errors='replace').splitlines()


panel('grade-result.png', 'Lab5 original grading: final COW build', 'evidence/lab5-grade.log',
      read('lab5-grade.log')[-30:])
panel('user-run.png', 'Lab5 default hello: normal exit and resource recovery',
      'evidence/lab5-qemu.log', read('lab5-qemu.log')[-15:])
cow = read('cow/qemu.log')
panel('cow-result.png', 'Lab5 independent COW checks', 'evidence/cow/qemu.log',
      [s for s in cow if '[COW]' in s or s.startswith('COW ') or 'init check' in s])
host = read('dual-gdb/host-gdb.log')
guest = read('dual-gdb/guest-gdb.log')
panel('dual-gdb-result.png', 'Lab5 native + guest GDB: U -> S -> U',
      'evidence/dual-gdb/{host,guest}-gdb.log',
      ['[Native GDB]'] + [s for s in host if s.startswith(('TCG guest', 'BEFORE:', 'AFTER:',
       'BEFORE SRET:', 'AFTER SRET', 'QEMU ECALL'))] + ['[Guest GDB]'] +
      [s for s in guest if s.startswith(('PASS:', 'GUEST ECALL'))])
