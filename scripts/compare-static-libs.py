#!/usr/bin/env python3
"""Compare two static libraries object by object.

    compare-static-libs.py <a.a> <b.a>

Each member is compared byte for byte after removing its .comment section (the compiler's version string: PacBrew's
clang 12.0.1 names its own repository there, the project's LLVM 12.0.1 does not). Prints the members that differ;
exit 0 when the member lists are equal (whether or not members differ), 1 when the lists differ.
"""
import os
import subprocess
import sys
import tempfile

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LLVM = os.path.join(REPO, 'toolchain', 'llvm-12.0.1', 'bin')


def members(path):
    data = open(path, 'rb').read()
    if data[:8] != b'!<arch>\n':
        sys.exit(f'{path}: not an ar archive')
    out, names, i = [], b'', 8
    while i < len(data):
        head = data[i:i + 60]
        name, size = head[:16].rstrip(), int(head[48:58])
        body = data[i + 60:i + 60 + size]
        if name == b'//':
            names = body
        elif name.startswith(b'/') and name[1:].isdigit():
            out.append((names[int(name[1:]):].split(b'/\n')[0].decode(), body))
        elif name != b'/':
            out.append((name.rstrip(b'/').decode(), body))
        i += 60 + size + (size & 1)
    return out


def normalized(body, tmp):
    src, dst = os.path.join(tmp, 'in.o'), os.path.join(tmp, 'out.o')
    open(src, 'wb').write(body)
    subprocess.run([os.path.join(LLVM, 'llvm-objcopy'), '--remove-section=.comment', src, dst], check=True)
    return open(dst, 'rb').read()


def main():
    a, b = members(sys.argv[1]), members(sys.argv[2])
    na, nb = sorted(n for n, _ in a), sorted(n for n, _ in b)
    if na != nb:
        print('member lists differ:', sorted(set(na) ^ set(nb)))
        return 1
    # members with the same name (libavcodec: ac3dsp.o and x86/ac3dsp.o) are paired by their order of appearance
    def keyed(ms):
        seen, out = {}, {}
        for name, body in ms:
            seen[name] = seen.get(name, 0) + 1
            out[(name, seen[name])] = body
        return out
    ka, kb = keyed(a), keyed(b)
    differ = []
    with tempfile.TemporaryDirectory() as tmp:
        for key, body in ka.items():
            if body != kb[key] and normalized(body, tmp) != normalized(kb[key], tmp):
                differ.append(key[0] if key[1] == 1 else f'{key[0]}#{key[1]}')
    print(f'{os.path.basename(sys.argv[1])}: {len(a)} members, {len(a) - len(differ)} identical (without .comment), '
          f'{len(differ)} differ: {" ".join(differ) if differ else "-"}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
