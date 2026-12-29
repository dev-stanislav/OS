"""Cross-build small, ordinary Windows PE applications without an installed SDK."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SOURCES = ROOT / 'examples' / 'windows'
CONSOLE = {'Hello32', 'Echo64'}


def build(source, output, x86, console, optimize='-O2', resources=None):
    """Create import libraries from the examples' shared declaration list."""
    # Clang may emit calls for struct copies and initializers even when
    # compiling freestanding C. Only referenced imports survive /opt:ref.
    imports = {'msvcrt': ['memset', 'memcpy', 'memmove']}
    headers = [SOURCES / 'win.h']
    if source.parent == SOURCES / 'games':
        headers.append(source.parent / 'arcade.h')
    declarations = '\n'.join(path.read_text(encoding='utf-8') for path in [*headers, source])
    for library, count, name in re.findall(r'^WIN\((\w+), (\d+), [^,]+, (\w+),', declarations, re.M):
        imports.setdefault(library, []).append(f'{name}@{count}' if x86 else name)
    for name in re.findall(r'^CRT\([^,]+, (\w+),', declarations, re.M):
        imports.setdefault('msvcrt', []).append(name)
    output.parent.mkdir(parents=True, exist_ok=True)
    target = 'i686' if x86 else 'x86_64'
    machine = 'x86' if x86 else 'x64'
    subsystem = 'console' if console else 'windows'
    with tempfile.TemporaryDirectory(prefix='winexamples-') as temp:
        work = Path(temp)
        obj = work / 'example.obj'
        subprocess.run(['clang', f'--target={target}-pc-windows-msvc', '-I', str(SOURCES), '-ffreestanding',
                        '-fno-stack-protector', '-Wall', '-Wextra', '-Werror', optimize, '-c', str(source),
                        '-o', str(obj)], check=True)
        libs = []
        for library, symbols in imports.items():
            definition = work / (library + '.def')
            lib = work / (library + '.lib')
            definition.write_text('LIBRARY ' + library + '.dll\nEXPORTS\n' + '\n'.join(sorted(set(symbols))) + '\n',
                                  encoding='ascii')
            subprocess.run(['llvm-dlltool', '-m', 'i386' if x86 else 'i386:x86-64', '-k', '-d', str(definition),
                            '-l', str(lib)], check=True)
            libs.append(str(lib))
        if resources:
            libs.append(str(resources))
        subprocess.run(['lld-link', '/nologo', '/timestamp:0', '/entry:start', '/nodefaultlib', '/opt:ref',
                        f'/subsystem:{subsystem}', f'/machine:{machine}', f'/out:{output}', str(obj), *libs], check=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    name = args.output.stem
    build(SOURCES / (name + '.c'), args.output, name.endswith('32'), name in CONSOLE)
