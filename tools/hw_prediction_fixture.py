"""Link the integrated HexenWorld prediction caller fixtures with the port."""
from pathlib import Path
import os
import subprocess
import sys

SRC = Path(__file__).resolve().parents[1] / 'engine/rust/src'
GC = '-Wl,-dead_strip' if sys.platform == 'darwin' else '-Wl,--gc-sections'

RESET_MUTANTS = [
    (f'{event} keeps pending input', 'clhw', f'\tHWCL_ResetPrediction ({arg});\n', '', 1)
    for event, arg in [('disconnect', 'false'), ('changing', 'hwcl_local.spectator'),
                       ('serverdata', 'data->spectator')]
]

# Decode the real client packet with the server reader, not a writer stub.
MOVE_READER = r'''
#include <stdlib.h>
typedef struct {
    int allowoverflow, overflowed;
    byte *data;
    int maxsize, cursize;
    const char *name;
} sizebuf_t;
typedef struct {
    byte msec;
    vec3_t angles;
    short forwardmove, sidemove, upmove;
    byte buttons, impulse, light;
} wire_cmd_t;
sizebuf_t net_message;
extern int msg_badread, msg_readcount;
extern void MSG_BeginReadingFrom (sizebuf_t *);
extern int MSG_ReadByte (void);
extern void MSG_ReadUsercmd (wire_cmd_t *, int);

static void read_move (byte *data, int len, wire_cmd_t cmds[3])
{
    net_message = (sizebuf_t){.data = data, .maxsize = len, .cursize = len};
    MSG_BeginReadingFrom (&net_message);
    if (MSG_ReadByte () != 3)
        abort ();
    for (int i = 0; i < 3; i++)
        MSG_ReadUsercmd (&cmds[i], i == 2);
    if (msg_badread || msg_readcount != len)
        abort ();
}
'''


def prediction_lib(work, mutant=None, *, entities=False):
    out = Path(work) / ('entities.a' if entities else 'mutant.a' if mutant is not None else 'predict.a')
    if mutant is None and out.exists():
        return out, GC
    root = SRC / 'lib.rs'
    if mutant is not None:
        root = Path(work) / 'lib.rs'
        if not root.exists():
            for module in ('msg_io.rs', 'sizebuf.rs', 'physent.rs'):
                (Path(work) / module).symlink_to(SRC / module)
            root.write_bytes((SRC / 'lib.rs').read_bytes())
        # Only the predictor changes between mutations in the same workspace.
        (Path(work) / 'cl_predict_hw.rs').write_text(mutant)
    subprocess.run([os.environ.get('RUSTC', 'rustc'), '--edition=2021',
                    '--cfg=feature="msg_io"', '--cfg=feature="sizebuf"',
                    '--crate-type=staticlib', '-O', '-Cpanic=abort',
                    *(['--cfg=feature="cl_entities_hw"', '--cfg=feature="cl_parse_h2"'] if entities else []),
                    '--cfg=feature="cl_predict_hw"', '-o', out, root], check=True)
    return out, GC
