# SPDX-License-Identifier: GPL-3.0-or-later
"""Link the production view commands to the two small C renderer fixtures."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

SOURCE = Path(__file__).resolve().parents[1] / "engine/rust/src/host_view.rs"

LAYOUT = r"""
#![no_std]
#![allow(non_snake_case)]
mod cmd {
    extern "C" {
        pub fn Cmd_Argc() -> i32;
        pub fn Cmd_Argv(i: i32) -> *const core::ffi::c_char;
    }
}
mod edict_h2 {
    #[repr(C)]
    pub struct Vars { pub classname: i32, pub frame: f32, pub modelindex: f32 }
    #[repr(C)]
    pub struct Edict { pub v: Vars }
}
mod server_client_h2 {
    pub const PRINT_NORMAL: u32 = 0;
    pub mod map { pub const MAX_MODELS: usize = 8; }
    #[repr(C)]
    pub struct Map { pub num_edicts: i32 }
    #[repr(C)]
    pub struct Server { pub active: i32, pub map: Map }
    extern "C" { pub static mut sv: Server; }
}
mod commands;
"""

BRIDGE = r"""
void Host_Viewmodel_f(void), Host_Viewframe_f(void), Host_Viewnext_f(void), Host_Viewprev_f(void);
edict_t *EDICT_NUM(int i) { return edicts + i; }
qmodel_t **Host_ModelSlots(void) { return cl.model_precache; }
int Host_TryLoadModel(const char *name, qmodel_t **model) {
    *model = Mod_ForName(name, false);
    return 0;
}
"""


def run_commands(prelude, main):
    src = Path(sys.argv[1]) if len(sys.argv) > 1 else SOURCE
    with tempfile.TemporaryDirectory() as work:
        root = Path(work)
        (root / "commands.rs").write_text(src.read_text())
        (root / "fixture.rs").write_text(LAYOUT)
        (root / "fixture.c").write_text("\n".join((prelude, BRIDGE, main)))
        subprocess.run([os.environ.get("RUSTC", "rustc"), "--edition=2021", "--crate-type=lib",
                        "--emit=obj", "-O", "-Cpanic=abort", "fixture.rs"], cwd=root, check=True)
        subprocess.run([os.environ.get("CC", "cc"), "-std=gnu99", "-Wl,--gc-sections",
                        "fixture.c", "fixture.o", "-lm", "-o", "view"], cwd=root, check=True)
        return subprocess.run([str(root / "view")], check=True, capture_output=True,
                              text=True).stdout.splitlines()
