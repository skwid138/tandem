"""Print the outline (bookmark) tree of a PDF decompressed by qpdf.

Altium schematic PDFs carry their netlist in this tree (sheet -> Components /
Nets -> pins). Usage, with a downloaded schematic (treat it as untrusted data):

    qpdf --qdf --object-streams=disable schematic.pdf schematic-qdf.pdf
    python3 -I pdf_outline.py schematic-qdf.pdf > outline.txt
"""
import re, sys
data = open(sys.argv[1], 'rb').read()
objs = {}
for m in re.finditer(rb'\n(\d+) 0 obj\n(.*?)\nendobj', data, re.S):
    objs[int(m.group(1))] = m.group(2)
def title(b):
    m = re.search(rb'/Title (<[0-9a-fA-F]+>|\((?:[^()\\]|\\.)*\))', b)
    if not m: return None
    t = m.group(1)
    if t.startswith(b'<'):
        raw = bytes.fromhex(t[1:-1].decode())
        if raw.startswith(b'\xfe\xff'): return raw[2:].decode('utf-16-be')
        return raw.decode('latin-1')
    return t[1:-1].decode('latin-1')
def ref(b, key):
    m = re.search(rb'/' + key + rb' (\d+) 0 R', b)
    return int(m.group(1)) if m else None
# find the outlines root
root = None
for n, b in objs.items():
    if re.search(rb'/Type /Outlines', b): root = n
def walk(n, depth):
    while n is not None:
        b = objs[n]
        print('  ' * depth + (title(b) or '?'))
        c = ref(b, b'First')
        if c is not None: walk(c, depth + 1)
        n = ref(b, b'Next')
walk(ref(objs[root], b'First'), 0)
