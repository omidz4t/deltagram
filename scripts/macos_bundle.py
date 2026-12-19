#!/usr/bin/env python3
"""Point a macOS app at its bundled libraries, and check that it is self-contained.

  macos_bundle.py relink <app>   rewrite the main binary's build-machine links
  macos_bundle.py verify <app>   fail if any binary needs a file outside the app,
                                 or if the app has another app's identifier

codesign only checks that files are unmodified, and launching the app on the
build machine finds the libraries it was linked against there. Neither notices
a link that is broken everywhere else.
"""
import os
from pathlib import Path
import plistlib
import re
import subprocess
import sys

# Not all of /System/: /System/Volumes/Data is the writable disk.
SYSTEM = ('/usr/lib/', '/System/Library/')
# With upstream's identifier macOS takes the app for Telegram Desktop.
IDENTIFIER = 'org.deltagram.desktop'
MACHO_MAGIC = {bytes.fromhex(m) for m in ('cffaedfe', 'cefaedfe', 'cafebabe', 'cafebabf')}
# Qt opens this at startup by name, so no load command mentions it.
COCOA = 'Contents/PlugIns/platforms/libqcocoa.dylib'
# LC_ID_DYLIB is a library's own name, not something it loads.
LOADS = {'LC_LOAD_DYLIB', 'LC_LOAD_WEAK_DYLIB', 'LC_REEXPORT_DYLIB',
         'LC_LOAD_UPWARD_DYLIB', 'LC_LAZY_LOAD_DYLIB'}


def parse_load_commands(text):
    """Return (dependencies, rpaths) from `otool -l` output."""
    deps, rpaths, command = [], [], None
    for line in text.splitlines():
        line = line.strip()
        if line.startswith('cmd '):
            command = line[4:]
        elif match := re.match(r'(name|path) (.+) \(offset \d+\)$', line):
            found = deps if command in LOADS else rpaths if command == 'LC_RPATH' else None
            if found is not None and match[2] not in found:
                found.append(match[2])
    return deps, rpaths


def load_commands(binary):
    return parse_load_commands(subprocess.check_output(['otool', '-l', str(binary)], text=True))


def info(app):
    with (app / 'Contents/Info.plist').open('rb') as plist:
        return plistlib.load(plist)


def main_binary(app):
    return app / 'Contents/MacOS' / info(app)['CFBundleExecutable']


def binaries(app):
    for path in sorted(app.rglob('*')):
        if path.is_file() and not path.is_symlink():
            with path.open('rb') as data:
                if data.read(4) in MACHO_MAGIC:
                    yield path


def bundled_name(dep):
    """Where macdeployqt puts a library, relative to Contents/Frameworks."""
    match = re.search(r'[^/]+\.framework/.+$', dep)
    return match[0] if match else os.path.basename(dep)


def plan_relink(app, deps):
    """Return ([(old, new)], [missing]) for every link to a build-machine path."""
    changes, missing = [], []
    for dep in deps:
        if not dep.startswith('/') or dep.startswith(SYSTEM):
            continue
        name = bundled_name(dep)
        if (app / 'Contents/Frameworks' / name).exists():
            changes.append((dep, f'@executable_path/../Frameworks/{name}'))
        else:
            missing.append(dep)
    return changes, missing


def unresolved(app, commands):
    """Return [(binary, dependency)] that the app does not carry itself.

    commands maps each binary to its (dependencies, rpaths).
    """
    main = main_binary(app)
    bundled = {binary.resolve() for binary in commands}

    def expand(path, loader, executable):
        for token, base in (('@executable_path', executable.parent),
                            ('@loader_path', loader.parent)):
            if path == token or path.startswith(token + '/'):
                return str(base) + path[len(token):]
        return path

    def carried(path):
        return Path(path).resolve() in bundled

    problems = []
    for binary, (deps, rpaths) in commands.items():
        # Helpers run as their own process; everything else loads into the app's.
        helper = binary.parent in (main.parent, app / 'Contents/Helpers')
        executable = binary if helper else main
        # An absolute rpath, even into this app, stops working once the app moves.
        search = [expand(p, binary, executable) for p in rpaths if p.startswith('@')]
        if not helper:
            search += [expand(p, main, main) for p in commands[main][1] if p.startswith('@')]
        swift = '/usr/lib/swift' in rpaths + ([] if helper else commands[main][1])
        for dep in deps:
            if dep.startswith(SYSTEM):
                continue
            if dep.startswith('@rpath/'):
                name = dep[len('@rpath/'):]
                # The Swift runtime is part of macOS, in the dyld cache and not on
                # disk. Its compatibility libraries are not, and must be bundled.
                found = (swift and name.startswith('libswift')
                         and not name.startswith('libswiftCompatibility')
                         or any(carried(f'{p}/{name}') for p in search))
            else:
                found = dep.startswith('@') and carried(expand(dep, binary, executable))
            if not found:
                problems.append((binary, dep))
    return problems


def relink(app):
    binary = main_binary(app)
    changes, missing = plan_relink(app, load_commands(binary)[0])
    for dep in missing:
        print(f'Not in Contents/Frameworks: {dep}', file=sys.stderr)
    if missing:
        return 1
    if changes:
        flags = [arg for old, new in changes for arg in ('-change', old, new)]
        subprocess.check_call(['install_name_tool', *flags, str(binary)])
    print(f'Relinked {len(changes)} libraries to Contents/Frameworks.')
    return 0


def verify(app):
    identifier = info(app).get('CFBundleIdentifier')
    if identifier != IDENTIFIER:
        print(f'The bundle identifier is {identifier}, not {IDENTIFIER}', file=sys.stderr)
        return 1
    commands = {binary: load_commands(binary) for binary in binaries(app)}
    problems = unresolved(app, commands)
    for binary, dep in problems:
        print(f'{binary.relative_to(app)} needs {dep}, which is not in the app', file=sys.stderr)
    if (app / COCOA) not in commands:
        print(f'{COCOA} is missing or not a library, so Qt cannot start', file=sys.stderr)
        return 1
    if not problems:
        print(f'All {len(commands)} binaries load only bundled and system libraries.')
    return 1 if problems else 0


if __name__ == '__main__':
    if len(sys.argv) != 3 or sys.argv[1] not in ('relink', 'verify'):
        sys.exit(__doc__)
    sys.exit({'relink': relink, 'verify': verify}[sys.argv[1]](Path(sys.argv[2])))
