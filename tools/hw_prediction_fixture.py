"""Link the integrated HexenWorld prediction caller fixtures with the port."""
from pathlib import Path
import os
import subprocess
import sys

SRC = Path(__file__).resolve().parents[1] / 'engine/rust/src'
GC = '-Wl,-dead_strip' if sys.platform == 'darwin' else '-Wl,--gc-sections'


def prediction_lib(work, mutant=None):
    out = Path(work) / ('mutant.a' if mutant is not None else 'predict.a')
    if mutant is None and out.exists():
        return out, GC
    root = SRC / 'lib.rs'
    if mutant is not None:
        for module in ('msg_io.rs', 'sizebuf.rs'):
            (Path(work) / module).symlink_to(SRC / module)
        # The water-jump regression mutates the ack seed in Rust, not the
        # callback. A mutant that fails to compile must fail the whole check.
        (Path(work) / 'cl_predict_hw.rs').write_text(mutant)
        root = Path(work) / 'lib.rs'
        root.write_bytes((SRC / 'lib.rs').read_bytes())
    subprocess.run([os.environ.get('RUSTC', 'rustc'), '--edition=2021',
                    '--cfg=feature="msg_io"', '--cfg=feature="sizebuf"',
                    '--crate-type=staticlib', '-O', '-Cpanic=abort',
                    '--cfg=feature="cl_predict_hw"', '-o', out, root], check=True)
    return out, GC
