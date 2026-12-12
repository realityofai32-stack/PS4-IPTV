#!/usr/bin/env bash
# PacBrew's libmpv 0.34.1 for the PS4 with chosen members rebuilt from mpv's own sources:
#   NG19  sub/sd_lavc.c + sd_lavc-layers.patch (picture subtitles drawn as libass-format layers,
#         see src/player/subtitle_layers.h)
#   NG20  the same, and common/msg.c as mpv 0.34.1 ships it: PacBrew's patch (msg-pacbrew.patch, the msg.c part of
#         its mpv.patch) sends every message to sceKernelDebugOutText() instead of the client buffers, so no
#         mpv or FFmpeg message ever reached V7 on the console (tests/v7-ng19fix1/FIX1.md section 5, tests/v7-ng20/)
#   NG22  both, and sub/sd_ass.c + sd_ass-v7.patch: text subtitle lines with no time on screen (Matroska
#         BlockDuration 0) shown for their reading time, text that is not UTF-8 read in the track's Windows code page
#         (v7_sub_set_codepage), and a log line per track (tests/v7-ng22/NG22.md)
#   NG23  all three, and demux/demux.c + demux-v7.patch: every subtitle packet a keyframe (a track whose file did not
#         mark them showed nothing after a seek served from the demuxer cache), a film's text subtitle tracks kept
#         read (v7_sub_keep_text_streams: a language change needs no refresh seek, which cleared the whole buffer), and
#         a log line per subtitle stream (tests/v7-ng23/NG23.md)
#
#   build-libmpv-v7.sh <new output directory> [NG19|NG20|NG22|NG23]   ->  <out>/libmpv.a, <out>/MANIFEST.txt   (default NG19)
#
# What it proves before it writes the library, for every rebuilt member:
#   1. the inputs are the expected ones (mpv 0.34.1 release tarball = PacBrew's source, the PacBrew libmpv.a);
#   2. the source as PacBrew built it (sd_lavc.c: unpatched; msg.c: with PacBrew's patch), compiled here with PacBrew's
#      flags (ps4vars.sh CFLAGS + mpv's waf flags), equals PacBrew's own object in every code and data section,
#      relocation and symbol (only DWARF differs) - so the toolchain, flags, headers and config.h are the ones PacBrew
#      used and the rebuilt object fits the rest of the library;
#   3. the new archive has the same members in the same order, and every member except the rebuilt ones is byte for
#      byte PacBrew's.
# config.h: sd_lavc.c depends on no config.h switch (checked: none of its headers tests a HAVE_ macro other than
# libavutil's AV_HAVE_BIGENDIAN), so an empty config.h is exact. msg.c's headers test HAVE_STDATOMIC (osdep/atomic.h),
# HAVE_GLOB_POSIX and HAVE_ANDROID (osdep/io.h; neither changes msg.c's object): step 2 proves HAVE_STDATOMIC=1.
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
[[ $# == 1 || $# == 2 ]] || { echo "usage: $0 <new output directory> [NG19|NG20|NG22|NG23]" >&2; exit 2; }
out="$(realpath -m "$1")"
generation="${2:-NG19}"
case "$generation" in
    NG19) members=(sd_lavc) ;;
    NG20) members=(sd_lavc msg) ;;
    NG22) members=(sd_lavc msg sd_ass) ;;
    NG23) members=(sd_lavc msg sd_ass demux) ;;
    *) echo "unknown libmpv generation: $generation" >&2; exit 2 ;;
esac
mkdir "$out"
sdk="$repo/toolchain/pacbrew/opt/pacbrew/ps4/openorbis"
ll="$repo/toolchain/llvm-12.0.1/bin"
tarball="$repo/toolchain/downloads/libmpv-0.34.1.tar.gz"
lib="$sdk/usr/lib/libmpv.a"
layers_patch="$repo/scripts/mpv-ps4/sd_lavc-layers.patch"
msg_patch="$repo/scripts/mpv-ps4/msg-pacbrew.patch"
ass_patch="$repo/scripts/mpv-ps4/sd_ass-v7.patch"
demux_patch="$repo/scripts/mpv-ps4/demux-v7.patch"

echo "32ded8c13b6398310fa27767378193dc1db6d78b006b70dbcbd3123a1445e746  $tarball" | sha256sum -c --quiet -
echo "a3b7b0808b93a4db3bd5a9b26c229a881626cc6ff962380019f0f92f6b3abff3  $lib" | sha256sum -c --quiet -
# the msg.c part of PacBrew's mpv.patch (sha256 7117f990... in its PKGBUILD), cut out unchanged
echo "2e3a25177b84ce70f08342960a4a3056e352a3335c7d38c52ca914f65ffd761e  $msg_patch" | sha256sum -c --quiet -

work="$out/work"
mkdir -p "$work/pacbrew"
(cd "$work/pacbrew" && "$ll/llvm-ar" x "$lib")

# PacBrew's ps4vars.sh CFLAGS, then mpv's waf flags (waftools/detections/compiler.py), from <tree>/build. The debug
# information names /mpv-0.34.1 and /v7 instead of this machine's folders (only DWARF changes: the identity check
# below compares the program's sections, which carry no path)
cc() {
    local tree="$1"
    shift
    (cd "$tree/build" && "$ll/clang" --target=x86_64-pc-freebsd12-elf -D__PS4__ -D__OPENORBIS__ -D__ORBIS__ -DPS4 \
        -D__BSD_VISIBLE -D_BSD_SOURCE -O2 -fPIC -funwind-tables -isysroot "$sdk" -isystem "$sdk/include" \
        -I"$sdk/usr/include" -D_ISOC99_SOURCE -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 -Wall -std=c11 -O2 -g \
        -fno-math-errno -I. -I.. -fdebug-prefix-map="$tree"=/mpv-0.34.1 -fdebug-prefix-map="$repo"=/v7 "$@")
}
sections() {   # the parts of an object that end up in the program (not DWARF), one hash each
    local f="$1"
    for s in .text .rodata.cst4 .rodata.cst8 .rodata.cst16 .rodata.str1.1 .rodata .data .data.rel.ro .bss .eh_frame; do
        printf '%s %s\n' "$s" "$("$ll/llvm-objcopy" -O binary --only-section="$s" "$f" /dev/stdout 2>/dev/null | sha256sum | cut -c1-64)"
    done
    # relocations of every non-DWARF section (a DWARF section's relocations move with the build paths)
    "$ll/llvm-readelf" -r "$f" | awk '/^Relocation section/ { skip = ($3 ~ /debug/); print $3; next } !skip && NF'
    "$ll/llvm-nm" "$f"
}
# tree <name> <config.h text>: a fresh mpv 0.34.1 source tree
tree() {
    local t="$work/$1"
    mkdir -p "$t"
    tar -xzf "$tarball" -C "$t"
    mkdir -p "$t/mpv-0.34.1/build"
    printf '%s' "$2" > "$t/mpv-0.34.1/build/config.h"
    echo "$t/mpv-0.34.1"
}
identical() {   # <PacBrew member> <object built here> <what>
    if ! cmp -s <(sections "$work/pacbrew/$1") <(sections "$2"); then
        diff <(sections "$work/pacbrew/$1") <(sections "$2") | head -20 >&2
        echo "$3 does not rebuild into PacBrew's $1: toolchain, flags or config differ" >&2
        exit 1
    fi
}

rebuilt=()
for m in "${members[@]}"; do
    case "$m" in
        sd_lavc)
            member=sd_lavc.c.21.o
            src="$(tree sd_lavc '')"
            cc "$src" -c ../sub/sd_lavc.c -o "$work/sd_lavc.unpatched.o"
            identical "$member" "$work/sd_lavc.unpatched.o" "the unpatched sd_lavc.c"
            (cd "$src" && patch -s -p1 < "$layers_patch")
            cc "$src" -Werror=implicit-function-declaration -c ../sub/sd_lavc.c -o "$work/$member"
            ;;
        msg)
            member=msg.c.21.o
            # PacBrew's msg.c (its patch applied) must rebuild into PacBrew's object: proves flags and config.h
            pac="$(tree msg-pacbrew $'#define HAVE_STDATOMIC 1\n')"
            (cd "$pac" && patch -s -p1 < "$msg_patch")
            cc "$pac" -c ../common/msg.c -o "$work/msg.pacbrew.o"
            identical "$member" "$work/msg.pacbrew.o" "PacBrew's msg.c"
            # then mpv's own msg.c, unchanged: messages go to the clients' buffers (mpv_request_log_messages)
            src="$(tree msg $'#define HAVE_STDATOMIC 1\n')"
            cc "$src" -Werror=implicit-function-declaration -c ../common/msg.c -o "$work/$member"
            # nothing else may differ: same defined symbols, and the only changed imports are the debug output
            # (gone) and stdout (mpv's terminal output; the PS4 libc has it, vo_tct.c imports it too)
            cmp <("$ll/llvm-nm" --defined-only "$work/pacbrew/$member" | awk '$2 ~ /^[A-Z]$/ {print $2, $3}') \
                <("$ll/llvm-nm" --defined-only "$work/$member" | awk '$2 ~ /^[A-Z]$/ {print $2, $3}') > /dev/null \
                || { echo "msg.c exports other symbols than PacBrew's" >&2; exit 1; }
            imports="$(diff <("$ll/llvm-nm" -u "$work/pacbrew/$member" | awk '{print $2}' | sort) \
                            <("$ll/llvm-nm" -u "$work/$member" | awk '{print $2}' | sort) | grep '^[<>]' | tr '\n' ' ' || true)"
            [[ "$imports" == "< sceKernelDebugOutText > stdout " ]] || { echo "msg.c imports differ: $imports" >&2; exit 1; }
            ;;
        sd_ass)
            member=sd_ass.c.21.o
            # config.h: sd_ass.c tests HAVE_POSIX and HAVE_JAVASCRIPT (its filter list), its headers HAVE_STDATOMIC;
            # the unpatched source must rebuild into PacBrew's object with them (proves the values)
            src="$(tree sd_ass $'#define HAVE_POSIX 1\n#define HAVE_JAVASCRIPT 0\n#define HAVE_STDATOMIC 1\n')"
            cc "$src" -c ../sub/sd_ass.c -o "$work/sd_ass.unpatched.o"
            identical "$member" "$work/sd_ass.unpatched.o" "the unpatched sd_ass.c"
            (cd "$src" && patch -s -p1 < "$ass_patch")
            cc "$src" -Werror=implicit-function-declaration -c ../sub/sd_ass.c -o "$work/$member"
            # the same symbols as PacBrew's, and one more: the player's code page setter
            extra="$(diff <("$ll/llvm-nm" --defined-only "$work/pacbrew/$member" | awk '$2 ~ /^[A-Z]$/ {print $2, $3}') \
                          <("$ll/llvm-nm" --defined-only "$work/$member" | awk '$2 ~ /^[A-Z]$/ {print $2, $3}') | grep '^[<>]' | tr '\n' ' ' || true)"
            [[ "$extra" == "> T v7_sub_set_codepage " ]] || { echo "sd_ass.c exports differ: $extra" >&2; exit 1; }
            ;;
        demux)
            member=demux.c.21.o
            # config.h: demux.c tests HAVE_LIBARCHIVE, its headers HAVE_STDATOMIC; the unpatched source must rebuild into
            # PacBrew's object with them (proves the values)
            src="$(tree demux $'#define HAVE_STDATOMIC 1\n#define HAVE_LIBARCHIVE 0\n')"
            cc "$src" -c ../demux/demux.c -o "$work/demux.unpatched.o"
            identical "$member" "$work/demux.unpatched.o" "the unpatched demux.c"
            (cd "$src" && patch -s -p1 < "$demux_patch")
            cc "$src" -Werror=implicit-function-declaration -c ../demux/demux.c -o "$work/$member"
            # the same symbols as PacBrew's, and one more: the player's switch for keeping text subtitle tracks read
            extra="$(diff <("$ll/llvm-nm" --defined-only "$work/pacbrew/$member" | awk '$2 ~ /^[A-Z]$/ {print $2, $3}') \
                          <("$ll/llvm-nm" --defined-only "$work/$member" | awk '$2 ~ /^[A-Z]$/ {print $2, $3}') | grep '^[<>]' | tr '\n' ' ' || true)"
            [[ "$extra" == "> T v7_sub_keep_text_streams " ]] || { echo "demux.c exports differ: $extra" >&2; exit 1; }
            # and no new import: the patch uses only what demux.c already links (atomics are compiled inline)
            imports="$(diff <("$ll/llvm-nm" -u "$work/pacbrew/$member" | awk '{print $2}' | sort) \
                            <("$ll/llvm-nm" -u "$work/$member" | awk '{print $2}' | sort) | grep '^[<>]' | tr '\n' ' ' || true)"
            [[ -z "$imports" ]] || { echo "demux.c imports differ: $imports" >&2; exit 1; }
            ;;
    esac
    rebuilt+=("$member")
done

cp "$lib" "$out/libmpv.a"
chmod u+w "$out/libmpv.a"
for member in "${rebuilt[@]}"; do
    "$ll/llvm-ar" r "$out/libmpv.a" "$work/$member"
done
"$ll/llvm-ranlib" "$out/libmpv.a"
cmp <("$ll/llvm-ar" t "$lib") <("$ll/llvm-ar" t "$out/libmpv.a")
python3 -I - "$lib" "$out/libmpv.a" "$work" "${rebuilt[@]}" <<'PY'
import sys
def members(path):
    data = open(path, 'rb').read()
    assert data[:8] == b'!<arch>\n'
    pos, out, names = 8, [], b''
    while pos < len(data):
        head = data[pos:pos + 60]
        name, size = head[:16].decode().strip(), int(head[48:58])
        body = data[pos + 60:pos + 60 + size]
        if name == '//':
            names = body
        elif name not in ('/', '/SYM64/'):
            if name.startswith('/') and name[1:].isdigit():
                off = int(name[1:])
                name = names[off:names.index(b'/\n', off)].decode()
            out.append((name.rstrip('/'), body))
        pos += 60 + size + (size & 1)
    return out
old, new, work, rebuilt = members(sys.argv[1]), members(sys.argv[2]), sys.argv[3], sys.argv[4:]
assert [n for n, _ in old] == [n for n, _ in new], "member order"
changed = [n for (n, a), (_, b) in zip(old, new) if a != b]
assert sorted(changed) == sorted(rebuilt), changed
for m in rebuilt:
    assert [b for n, b in new if n == m] == [open(f"{work}/{m}", 'rb').read()], f"the archive holds another {m}"
print(f"{len(old)} members, {len(old) - len(rebuilt)} byte-identical, changed: {' '.join(changed)}")
PY
{
    echo "libmpv for V7 Player ($generation): PacBrew ps4-openorbis-libmpv 0.34.1-6 with ${rebuilt[*]} rebuilt:"
    for member in "${rebuilt[@]}"; do
        case "$member" in
            sd_lavc.c.21.o) echo "  sd_lavc.c.21.o from sub/sd_lavc.c + scripts/mpv-ps4/sd_lavc-layers.patch" ;;
            msg.c.21.o) echo "  msg.c.21.o from common/msg.c as mpv 0.34.1 ships it (PacBrew's patch, scripts/mpv-ps4/msg-pacbrew.patch, not applied)" ;;
            sd_ass.c.21.o) echo "  sd_ass.c.21.o from sub/sd_ass.c + scripts/mpv-ps4/sd_ass-v7.patch" ;;
            demux.c.21.o) echo "  demux.c.21.o from demux/demux.c + scripts/mpv-ps4/demux-v7.patch" ;;
        esac
    done
    echo "All other members are PacBrew's, byte for byte."
    files=("$tarball" "$lib" "$layers_patch" "$work/sd_lavc.unpatched.o" "$work/pacbrew/sd_lavc.c.21.o" "$work/sd_lavc.c.21.o")
    if [[ " ${rebuilt[*]} " == *" msg.c.21.o "* ]]; then
        files+=("$msg_patch" "$work/msg.pacbrew.o" "$work/pacbrew/msg.c.21.o" "$work/msg.c.21.o")
    fi
    if [[ " ${rebuilt[*]} " == *" sd_ass.c.21.o "* ]]; then
        files+=("$ass_patch" "$work/sd_ass.unpatched.o" "$work/pacbrew/sd_ass.c.21.o" "$work/sd_ass.c.21.o")
    fi
    if [[ " ${rebuilt[*]} " == *" demux.c.21.o "* ]]; then
        files+=("$demux_patch" "$work/demux.unpatched.o" "$work/pacbrew/demux.c.21.o" "$work/demux.c.21.o")
    fi
    sha256sum "${files[@]}" "$out/libmpv.a" | sed "s|$out/||; s|$repo/||"
} > "$out/MANIFEST.txt"
rm -rf "$work"
echo "built $out/libmpv.a"
