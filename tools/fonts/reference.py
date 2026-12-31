"""Generate independent CPU test controls using the Python FGP2 reader."""

from hashlib import sha256
import json
from math import floor
from pathlib import Path

from base import ROOT, BASELINE, LINE_HEIGHT, prepared, BASE_HEADER
from polar import HEIGHT
from read_pack import read_glyph, read_pack


def scaled(record):
    face, advance, paths = read_glyph(record)
    scale = 100/(32*HEIGHT[face])
    width = advance*32*scale

    def point(p):
        return [p[0]*scale - width/2, p[1]*scale + BASELINE, 0]

    return width, [(list(map(point, e)), e[0] != e[1] or e[2] != e[3])
                   for path in paths for e in path]


def rounded(v):
    n = floor(v*1e7+0.5)
    return n/10000000 if n % 10000000 else n//10000000


def checksum(edges):
    canon = [[[[rounded(v) for v in p] for p in edge], soft] for edge, soft in edges]
    return sha256(json.dumps(canon, separators=(',', ':')).encode()).hexdigest()


def layout(text, glyphs):
    lines = text.split('\n')
    for i, line in enumerate(lines):
        y = ((len(lines)-1)/2-i)*LINE_HEIGHT
        row = [glyphs.get(c, glyphs['?']) for c in line]
        x = -sum(w for w, _ in row)/2
        for width, edges in row:
            dx = x+width/2
            for points, soft in edges:
                yield dict(points=[[px+dx,py+y,0] for px,py,_ in points], soft=soft)
            x += width


if __name__ == '__main__':
    directory = ROOT / 'tests/scenes'
    old = json.loads((directory / 'text-glyph-reference.json').read_text(encoding='utf-8'))
    labels = [item['text'] for item in old['layouts']] + ['ȚҚӨệ\nỮằƁɛ']
    data = prepared('base')
    glyphs = {chr(cp):scaled(record) for cp, record in read_pack(data)}
    reference = dict(source=BASE_HEADER.relative_to(ROOT).as_posix(), fontSHA256=sha256(data).hexdigest(),
                     glyphs={c:dict(segments=len(e),digest=checksum(e)) for c, (_,e) in glyphs.items()},
                     layouts=[dict(text=t,curves=list(layout(t,glyphs))) for t in labels])
    (directory / 'text-packed-reference.json').write_text(
        json.dumps(reference, ensure_ascii=False, separators=(',', ':'))+'\n', encoding='utf-8', newline='\n')
