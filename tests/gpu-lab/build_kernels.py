#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Compiles kernels.cl for the PS4's GPU and writes the code as a C++ header.

    build_kernels.py <clang's folder> <kernels.cl> <output folder> [C++ namespace, default gpukernels]

Nothing unsafe may reach the console, so this refuses a kernel that

  - contains an instruction that is not on the list below. The important ones that are missing: FLAT instructions (they
    hang the PS4's GPU), DS instructions (local memory; the 128-bit ones return wrong data there) and images. These two
    facts come from garlic-llm (GPL-3.0, see NOTICE.txt), which found them on consoles; no code was taken from it
  - needs local memory, scratch memory or registers the lab does not fill in

LLVM 12 cannot disassemble this GPU generation. So the compiler prints its assembly, that text is checked, and it is
assembled again: only when this gives exactly the bytes of the object file is the check valid for them.

The values the GPU needs (registers, argument positions) come from the compiler's own descriptor and metadata, never
from a hand-written list.
"""

import re
import struct
import subprocess
import sys
from pathlib import Path

FLAGS = ["-x", "cl", "-cl-std=CL1.2", "-target", "amdgcn-amd-amdhsa", "-mcpu=bonaire", "-nogpulib", "-O3",
         "-cl-kernel-arg-info",     # the arguments' names in the metadata (not in the code)
         "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
         # global memory through buffer instructions, never FLAT
         "-Xclang", "-target-feature", "-Xclang", "-flat-for-global",
         "-Xclang", "-target-feature", "-Xclang", "-enable-ds128"]

# every instruction a kernel may use
ALLOWED = re.compile(r"^(s_(?!barrier|sendmsg|setreg|trap|dcache|atc|swappc|setpc|getpc|call|rfe|cbranch_[gi]_fork|"
                     r"cbranch_join)[a-z0-9_]+"
                     r"|v_[a-z0-9_]+"
                     r"|buffer_(load|store)_(ubyte|dword|dwordx2|dwordx3|dwordx4)|buffer_store_byte)$")
NEEDED_BITS = {0: 4, 3: 2}          # user registers the lab fills in: the (unused) scratch buffer, the arguments' address


def run(cmd):
    r = subprocess.run([str(c) for c in cmd], capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(f"failed: {' '.join(str(c) for c in cmd)}\n{r.stderr}")
    return r.stdout


def elf(data):
    """(sections: name -> (bytes, index), symbols: name -> (section name, value, size))"""
    shoff, = struct.unpack_from("<Q", data, 0x28)
    size, count, names_at = struct.unpack_from("<HHH", data, 0x3A)
    heads = [struct.unpack_from("<IIQQQQIIQQ", data, shoff + i * size) for i in range(count)]

    def text(table, at):
        start = heads[table][4] + at
        return data[start:data.index(b"\0", start)].decode()

    names = [text(names_at, h[0]) for h in heads]
    sections = {names[i]: data[h[4]:h[4] + h[5]] for i, h in enumerate(heads) if h[1] not in (0, 8)}
    symbols = {}
    for h in heads:
        if h[1] == 2:               # symbol table
            for at in range(h[4], h[4] + h[5], 24):
                name, _, _, section, value, length = struct.unpack_from("<IBBHQQ", data, at)
                if name and 0 < section < count:
                    symbols[text(h[6], name)] = (names[section], value, length)
    return sections, symbols


def check_instructions(asm, kernels):
    """Every instruction of every kernel, from the printed assembly. Returns {kernel: {instruction: count}}."""
    used, current = {}, None
    for line in asm.splitlines():
        code = line.split(";")[0].rstrip()
        label = re.match(r"^([A-Za-z_.$][\w.$]*):", code)
        if label:
            if label[1] in kernels:
                current = label[1]
                used[current] = {}
            continue
        if re.match(r"^\s+\.(section|text)\b", code) or re.match(r"^\s+\.end_amdhsa_kernel", code):
            current = None
            continue
        m = re.match(r"^\s+([a-z][a-z0-9_]*)(\s|$)", code)
        if m and not code.lstrip().startswith("."):
            if current is None:
                sys.exit(f"an instruction outside of every kernel: {code.strip()}")
            name = re.sub(r"_(e32|e64|sdwa|dpp)$", "", m[1])
            if not ALLOWED.match(name):
                sys.exit(f"{current}: the instruction {m[1]} is not allowed: {code.strip()}")
            used[current][name] = used[current].get(name, 0) + 1
    return used


def arguments(asm, name):
    """The arguments of a kernel from the compiler's metadata: ([(name, offset, size, kind)], bytes in all).
    (LLVM 12's descriptor does not hold the size.)"""
    meta = asm[asm.index(".amdgpu_metadata"):asm.index(".end_amdgpu_metadata")]
    for part in re.split(r"\n  - (?=\.)", meta)[1:]:
        if not re.search(r"\.name:\s+" + re.escape(name) + r"\s*$", part, re.M):
            continue
        block = re.search(r"\.args:\n(.*?)\n    \.[a-z]", part, re.S)
        if not block:
            sys.exit(f"{name}: no arguments in the metadata")
        out = []
        for arg in re.split(r"\n\s+- (?=\.)", "\n" + block[1])[1:]:
            # ("n" could mean "no" in YAML, so the compiler writes such a name as "!str n")
            fields = {k: v.strip("'\"") for k, v in re.findall(r"\.(\w+):\s+(?:!str\s+)?(\S+)", arg)}
            if fields.get("value_kind", "").startswith("hidden_"):
                continue            # not used without the OpenCL library
            if not fields.get("name", "").isidentifier():
                sys.exit(f"{name}: an argument has no usable name ({arg!r})")
            out.append((fields["name"], int(fields["offset"]), int(fields["size"]), fields["value_kind"]))
        # the lab starts groups of 64 x 1 x 1 items: any other size would leave items out or start too many
        group = re.search(r"\.reqd_workgroup_size:\n((?:\s+- \d+\n)+)", part)
        if not group or [int(n) for n in re.findall(r"\d+", group[1])] != [64, 1, 1]:
            sys.exit(f"{name}: not made for groups of 64 x 1 x 1 items")
        return out, int(re.search(r"\.kernarg_segment_size:\s+(\d+)", part)[1])
    sys.exit(f"{name}: not in the metadata")


def main():
    tools, source, out = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
    namespace = sys.argv[4] if len(sys.argv) > 4 else "gpukernels"
    if not namespace.isidentifier():
        sys.exit(f"not a namespace: {namespace}")
    out.mkdir(parents=True, exist_ok=True)
    asm, obj, again = out / "kernels.s", out / "kernels.o", out / "kernels-again.o"
    run([tools / "clang", *FLAGS, "-S", source, "-o", asm])
    run([tools / "clang", *FLAGS, "-c", source, "-o", obj])
    run([tools / "clang", "-target", "amdgcn-amd-amdhsa", "-mcpu=bonaire", "-nogpulib", "-c", "-x", "assembler", asm,
         "-o", again])
    sections, symbols = elf(obj.read_bytes())
    sections_again, symbols_again = elf(again.read_bytes())
    code = sections[".text"]
    if code != sections_again[".text"] or sections[".rodata"] != sections_again[".rodata"]:
        sys.exit("the printed assembly is not what is in the object file: nothing about it can be checked")
    if ".rela.text" in sections:
        sys.exit("the code needs relocations (it calls or reads something that is not in it)")

    names = sorted(n[:-3] for n in symbols if n.endswith(".kd"))
    used = check_instructions(asm.read_text(), names)
    if sorted(used) != names:
        sys.exit(f"not every kernel was checked: {sorted(used)} of {names}")

    lines = ["// Generated by build_kernels.py: do not edit.", "#pragma once", "#include <cstdint>", "",
             f"namespace {namespace} {{", "", f"    constexpr uint32_t CODE_BYTES = {len(code)};", "",
             "    alignas(256) inline const uint8_t CODE[CODE_BYTES] = {"]
    for at in range(0, len(code), 20):
        lines.append("            " + " ".join(f"0x{b:02x}," for b in code[at:at + 20]))
    lines += ["    };", ""]
    report = []
    for name in names:
        section, value, size = symbols[name + ".kd"]
        if section != ".rodata" or size != 64:
            sys.exit(f"{name}: unexpected descriptor")
        kd = sections[section][value:value + 64]
        local, scratch = struct.unpack_from("<II", kd, 0)
        rsrc1, rsrc2, properties = struct.unpack_from("<IIH", kd, 48)
        start = symbols[name][1]
        if local or scratch:
            sys.exit(f"{name}: needs {local} bytes of local and {scratch} of scratch memory")
        if start % 256:
            sys.exit(f"{name}: the code does not start at a multiple of 256")
        user, arguments_at = 0, None
        for bit in range(7):
            if properties & (1 << bit):
                if bit not in NEEDED_BITS:
                    sys.exit(f"{name}: wants registers the lab does not fill in (bit {bit})")
                if bit == 3:
                    arguments_at = user
                user += NEEDED_BITS[bit]
        if arguments_at is None or (rsrc2 >> 1) & 31 != user:
            sys.exit(f"{name}: the registers do not add up ({user}, rsrc2 0x{rsrc2:08x})")
        if not (rsrc2 >> 7) & 1 or (rsrc2 >> 9) & 1 or (rsrc2 >> 10) & 1 or (rsrc2 >> 11) & 3:
            sys.exit(f"{name}: needs other group or item numbers (rsrc2 0x{rsrc2:08x})")
        if rsrc2 & 1:
            sys.exit(f"{name}: scratch is switched on")
        args, arg_bytes = arguments(asm.read_text(), name)
        if args[-1][1] + args[-1][2] > arg_bytes:
            sys.exit(f"{name}: the arguments do not fit")
        struct_name = name[0].upper() + name[1:] + "Args"
        lines.append(f"    struct {struct_name} {{")
        at, pad = 0, 0
        for arg, offset, length, kind in args:
            if offset != at:
                lines.append(f"        uint8_t pad{pad}[{offset - at}] = {{}};")
                pad += 1
            kind_ok = (kind == "global_buffer" and length == 8) or (kind == "by_value" and length == 4)
            if not kind_ok:
                sys.exit(f"{name}: argument {arg} is a {kind} of {length} bytes")
            lines.append(f"        {'uint64_t' if length == 8 else 'uint32_t'} {arg} = 0;")
            at = offset + length
        lines.append("    };")
        for arg, offset, _, _ in args:
            lines.append(f"    static_assert(__builtin_offsetof({struct_name}, {arg}) == {offset}, \"{name}.{arg}\");")
        lines.append("")
        report.append((name, start, size, rsrc1, rsrc2, user, arguments_at, arg_bytes, used[name]))
    lines += ["    struct Kernel {", "        const char *name;", "        uint32_t start;            // in CODE",
              "        uint32_t rsrc1, rsrc2;", "        uint32_t userRegisters, argumentRegister;",
              "        uint32_t argumentBytes;", "    };", ""]
    for name, start, _, rsrc1, rsrc2, user, at, arg_bytes, _ in report:
        lines.append(f"    inline const Kernel {name} = {{\"{name}\", {start}, 0x{rsrc1:08x}u, 0x{rsrc2:08x}u, "
                     f"{user}, {at}, {arg_bytes}}};")
    lines += ["", "    inline const Kernel *const ALL[] = {" + ", ".join("&" + n for n in names) + "};", "}", ""]
    header = out / "kernels_gen.h"
    text = "\n".join(lines)
    if not header.exists() or header.read_text() != text:
        header.write_text(text)
    for name, start, _, rsrc1, rsrc2, user, at, _, instructions in report:
        vgprs, sgprs = ((rsrc1 & 63) + 1) * 4, (((rsrc1 >> 6) & 15) + 1) * 8
        memory = sum(n for i, n in instructions.items() if i.startswith("buffer_"))
        print(f"{name}: {sum(instructions.values())} instructions ({memory} memory), {vgprs} vector and {sgprs} "
              f"scalar registers, arguments in s{at}")
    print(f"OK: {len(names)} kernels, {len(code)} bytes, every instruction checked, printed assembly = object code")


if __name__ == "__main__":
    main()
