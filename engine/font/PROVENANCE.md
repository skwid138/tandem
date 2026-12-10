# Engine font: provenance

The engine draws all text itself ([ADR-0002](../../docs/adr/0002-engine-owned-framebuffer.md)) with one bitmap font, vendored here unmodified.

| Field | Value |
|---|---|
| Font | X11 misc-fixed, `-Misc-Fixed-Medium-R-Normal--10-100-75-75-C-60-ISO10646-1` (6 × 10 px cell, ascent 8, descent 2) |
| File | `6x10.bdf` (upstream header: `$ucs-fonts: 6x10.bdf,v 1.35 2006-01-05 mgk25 Rel $`) |
| Upstream | X.org `font/misc-misc`, tag `font-misc-misc-1.1.3`, commit `c4e2af05583764fae3d0b2aa20d5c93b031cbcbf` |
| Source URL | https://gitlab.freedesktop.org/xorg/font/misc-misc/-/raw/c4e2af05583764fae3d0b2aa20d5c93b031cbcbf/6x10.bdf |
| SHA-256 | `99abf27fa2ca5a5171cad3df13aed2d4c55e73698cb141981b3e2268c733f64c` |
| License | Public domain. The BDF's `COPYRIGHT` property says "Public domain terminal emulator font. Share and enjoy."; upstream `COPYING` (vendored as `COPYING`, sha256 `1711d038bca0efb51b5114e902412019d1c21531882866b1a6908c6386268cfb`) says "Public domain font. Share and enjoy." |
| Retrieved | 2026-12-10 |

**Why this font [I]:** a 6 px advance gives 40 columns on the 240 px display, which the content format's length limits assume. At 10 px per line the screen holds a title bar, eleven text lines and a footer. It is public domain, so it carries no attribution or license obligation into the firmware.

## Generated table

`generate_font.py` (Python standard library only) turns the printable ASCII glyphs, 0x20 to 0x7E, into `engine/src/font_6x10.cpp`: 95 glyphs × 10 bytes = 950 bytes of flash. It refuses a BDF with a different SHA-256, and its output is deterministic.

```sh
python3 -I engine/font/generate_font.py
python3 -I engine/font/generate_font.py --check
```

The second command exits 1 if the committed table no longer matches the generator. CTest runs it as `tandem_font_table_up_to_date` when a Python 3 interpreter is found.
