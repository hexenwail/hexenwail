#!/usr/bin/env python3
"""Exercise the legacy compilers' fixed-size tables (#792): test_hcc_limits.py HCC DHCC."""

from pathlib import Path
import subprocess
import sys
import tempfile

from qcdis import Progs


def compile_case(compiler, name, source, error=None, flags=()):
    with tempfile.TemporaryDirectory() as work:
        src = Path(work)
        (src / 'progs.src').write_text('progs.dat\ncase.hc\n')
        (src / 'case.hc').write_text(source + '\n')
        r = subprocess.run([compiler, '-src', work, *flags], capture_output=True, text=True)
        log = r.stdout + r.stderr
        image = src / 'progs.dat'
        if error is None:
            if r.returncode == 0 and image.exists():
                return Progs(str(image))
        elif r.returncode == 1 and error in log and not image.exists():
            return
        raise AssertionError(f'{compiler} {name}: expected {error or "success"}, '
                             f'exit {r.returncode}, image={image.exists()}\n{log[-500:]}')


def check(compiler, dhcc):
    eight = ', '.join(f'float p{i}' for i in range(8))
    nine = eight + ', float p8'
    compile_case(compiler, 'eight', f'float({eight}) f = {{ return p7; }};')
    compile_case(compiler, 'nine', f'float({nine}) f = {{ return p8; }};',
                 'more than 8 parameters')
    if not dhcc:
        compile_case(compiler, 'eight-c', f'float f({eight}) {{ return p7; }}')
        compile_case(compiler, 'nine-c', f'float f({nine}) {{ return p8; }}',
                     'more than 8 parameters')
        compile_case(compiler, 'excess initializer', 'float a[1] = {1, 2};',
                     'element count mismatch')
    else:
        compile_case(compiler, 'negative array', 'float a[-1];', 'bad array size')
        compile_case(compiler, 'reused array', 'float a[2]; float a[3] = {1, 2, 3};',
                     'array initializer exceeds allocated globals')

    # Both tables reserve entry zero. Exercise the last usable slot too.
    functions = ''.join(f'void() f{i} = #2;\n' for i in range(8191))
    assert compile_case(compiler, 'functions', functions).n_fn == 8192
    extra = 'void() last = #2;' if dhcc else 'void last() { }'
    compile_case(compiler, 'function overflow', functions + extra, 'too many functions')
    fields = ''.join(f'.float f{i};\n' for i in range(2047))
    assert compile_case(compiler, 'fields', fields).n_fd == 2048
    compile_case(compiler, 'field overflow', fields + '.float last;', 'too many field definitions')
    arrays = ''.join(f'vector a{i}[1024];\n' for i in range(86))
    compile_case(compiler, 'register overflow', arrays, 'too many global registers')

    literal = 'x' * 2047
    compile_case(compiler, 'literal', f'string s = "{literal}";')
    compile_case(compiler, 'long literal', f'string s = "{literal}x";', 'string literal too long')
    # dhcc always interns strings. Use distinct values to exhaust its heap.
    strings = ''.join(f'string s{i} = "{i:04}{literal[:2043]}";\n' for i in range(512))
    compile_case(compiler, 'heap overflow', strings, 'string heap exceeds')
    repeated = ''.join(f'string s{i} = "{literal}";\n' for i in range(512))
    assert compile_case(compiler, 'interned', repeated, flags=() if dhcc else ('-os',)).n_str < 8192
    print(f'PASS: {compiler} declaration and table limits')


if __name__ == '__main__':
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    check(sys.argv[1], False)
    check(sys.argv[2], True)
