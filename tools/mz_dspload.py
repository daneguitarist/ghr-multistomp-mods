"""mz_dspload.py <backup folder> - list the DSP load every effect in a pedal
backup declares (Claude's helper, read-only: it only reads files on the PC).

The pedal adds up these declared numbers and refuses a patch that goes past
its budget, so a DIY effect has to declare an honest one. Comparing against
Zoom's own effects is how we pick ours."""
import struct, sys
from pathlib import Path

GROUPS = {1: "DYNAMICS", 2: "FILTER", 3: "DRIVE", 4: "PREAMP", 6: "MODULATION",
          7: "SFX", 8: "DELAY", 9: "REVERB"}

def read(p):
    b = p.read_bytes()
    if b[:4] != b"ZDLF":
        return None
    group = b[95]
    eid = struct.unpack_from("<I", b, 96)[0]
    name = b[100:111].split(b"\0")[0].decode("ascii", "replace")
    i = b.find(b"INFO")
    if i < 0:
        return None
    n = struct.unpack_from("<I", b, i + 4)[0]
    if n < 4 or i + 8 + n > len(b):
        return None
    info = b[i + 8:i + 8 + n]
    load = struct.unpack_from("<f", info, n - 4)[0]
    word0 = struct.unpack_from("<I", info, 0)[0] if n >= 8 else 0
    di = b.find(b"DATA")
    code = struct.unpack_from("<I", b, di + 4)[0] if di >= 0 else 0
    return name, group, eid, load, word0, code

rows = []
for p in sorted(Path(sys.argv[1]).rglob("*")):
    if p.suffix.upper() == ".ZD2":
        r = read(p)
        if r:
            rows.append((p.name,) + r)
print(f"{len(rows)} effects read from {sys.argv[1]}")
print(f"{'file':14s} {'name':11s} {'category':10s} {'id':8s} {'dspload':>8s} {'code':>7s}")
for f, name, g, eid, load, w0, code in sorted(rows, key=lambda r: (r[2], r[4])):
    print(f"{f:14s} {name:11s} {GROUPS.get(g, hex(g)):10s} {eid:08x} {load:8.2f} {code:7d}")
if rows:
    loads = sorted(r[4] for r in rows)
    print(f"\nlowest {loads[0]:.2f}, median {loads[len(loads)//2]:.2f}, highest {loads[-1]:.2f}"
          f"  (the pedal's budget is 270 per patch)")
