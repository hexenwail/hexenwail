#!/usr/bin/env python3
"""Run the Win64 client entry point and h2ded from a Unicode install (#647).

Run on Windows from a directory containing both executables, the client's
DLLs and tools/mk-synth-testgame.py's data1. The client uses -dedicated so
WinMain runs without requiring a GPU. Never run in the original directory:
the engine writes qconsole.log to its working directory, even with -basedir.
"""
from pathlib import Path
import re
import shutil
import subprocess
import tempfile


def launch(exe, cwd, *args):
    log = cwd / 'qconsole.log'
    log.unlink(missing_ok=True)
    # Dedicated servers require a network driver. Only listen on loopback.
    cmd = [exe, '-dedicated', '-ip', '127.0.0.1', '-testdata', *args,
           '+map', 'synth1', '+status', '+quit']
    print(subprocess.list2cmdline(cmd), flush=True)
    try:
        subprocess.run(cmd, cwd=cwd, timeout=30, check=True)
        # Only an active server reports the map in status. The command line
        # in the log also contains synth1, even when the map fails to load.
        if not re.search(rb'(?m)^map:[ \t]+synth1[ \t]*\r?$', log.read_bytes()):
            raise SystemExit(f'{exe.name} did not start synth1')
    except (subprocess.SubprocessError, SystemExit):
        if log.exists():
            print(log.read_text(encoding='utf-8', errors='replace'))
        raise
    print('status: synth1 active')


def main():
    if not Path('data1/hexenwail-testdata.txt').is_file():
        raise SystemExit('Run from the staged synthetic game directory')
    with tempfile.TemporaryDirectory() as tmp:
        install = Path(tmp) / 'Hexen II café 漢字'
        empty = Path(tmp) / '別の場所'
        empty.mkdir()
        shutil.copytree('data1', install / 'data1')
        for dll in Path.cwd().glob('*.dll'):
            shutil.copy2(dll, install)
        for name in ('hexenwail.exe', 'h2ded.exe'):
            exe = install / name
            shutil.copy2(name, exe)
            launch(exe, install)
            # No data in cwd: losing or splitting -basedir must fail.
            launch(exe, empty, '-basedir', install)


if __name__ == '__main__':
    main()
