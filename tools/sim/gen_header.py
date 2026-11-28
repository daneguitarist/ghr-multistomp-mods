"""gen_header.py <manifest.json> <out sh_params.h> <out defaults.txt>
Runs Stomphacks' own header generator on a manifest (so the simulator sees exactly
the knob slots the pedal will), and writes the knob defaults for sim.c.
Set STOMPHACKS to your Stomphacks checkout (default: ./stomphacks)."""
import os, sys
sys.path.insert(0, os.path.join(os.environ.get('STOMPHACKS', 'stomphacks'), 'tools'))
from pathlib import Path
import zd2_make_effect as z
m=z.load_manifest(Path(sys.argv[1]))
Path(sys.argv[2]).write_text(z.gen_params_header(m))
# defaults for the harness: slot, default coeff
with open(sys.argv[3],'w') as f:
    for p in m['params']:
        f.write(f"{p['slot']} {z.param_default_coeff(p):.9g} {p['max']} {1 if p.get('curve')=='stock_vol' else 0} {p['name']}\n")
