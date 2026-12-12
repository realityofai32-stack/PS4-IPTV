#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# build_kernels.py must accept the lab's kernels and refuse each of these bad ones for the right reason.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"; repo="$(cd "$here/../.." && pwd)"
tools="$repo/toolchain/llvm-12.0.1/bin"; root="${V7_TEST_OUT:-$repo/build/ng3-gpulab}"
mkdir -p "$root"
work="$(mktemp -d "$root/neg.XXXXXX")"
python3 "$here/build_kernels.py" "$tools" "$here/kernels.cl" "$work/good" | tail -1

refuse() {   # name, script, source, expected text
    local out rc=0
    out="$(python3 "$2" "$tools" "$3" "$work/$1" 2>&1)" || rc=$?
    if [[ $rc -eq 0 ]] || ! grep -qE "$4" <<<"$out"; then
        echo "FAIL $1 was not refused as expected (code $rc): $(head -2 <<<"$out")"; exit 1
    fi
    echo "refused $1: $(head -1 <<<"$out" | cut -c1-110)"
}
bad() { cp "$here/kernels.cl" "$work/$1.cl"; printf '%s\n' "$2" >> "$work/$1.cl"; }

# the lab's own kernels without the flag that keeps FLAT instructions out
python3 - "$here/build_kernels.py" "$work/noflag.py" <<'PY'
import sys
s = open(sys.argv[1]).read()
flag = '         "-Xclang", "-target-feature", "-Xclang", "-flat-for-global",\n'
assert s.count(flag) == 1
open(sys.argv[2], 'w').write(s.replace(flag, ''))
PY
refuse flat "$work/noflag.py" "$here/kernels.cl" 'flat_'

bad lds 'KERNEL void bad(__global uint *restrict out) { __local uint t[64]; t[ITEM()] = ITEM(); out[ITEM()] = t[63 - ITEM()]; }'
bad call '__attribute__((noinline)) static uint f(uint x) { return x * 3 + 1; } KERNEL void bad(__global uint *restrict out) { out[ITEM()] = f(ITEM()); }'
bad ids 'KERNEL void bad(__global uint *restrict out) { out[ITEM()] = __builtin_amdgcn_workgroup_id_z(); }'
bad scratch 'KERNEL void bad(__global uint *restrict out, uint n) { uint t[200]; for (uint i = 0; i < 200; i++) t[i] = i * n; out[ITEM()] = t[n % 200]; }'
# (in a group of 64 = one wave the compiler leaves a barrier out: it needs a larger group to exist)
bad barrier '__kernel __attribute__((reqd_work_group_size(128, 1, 1))) void bad(__global uint *restrict out) { __builtin_amdgcn_s_barrier(); out[ITEM()] = 1; }'
bad size128 '__kernel __attribute__((reqd_work_group_size(128, 1, 1))) void bad(__global uint *restrict out) { out[ITEM()] = 1; }'
bad nosize '__kernel void bad(__global uint *restrict out) { out[ITEM()] = 1; }'
refuse lds "$here/build_kernels.py" "$work/lds.cl" 'ds_|local'
refuse call "$here/build_kernels.py" "$work/call.cl" 'relocations'
refuse ids "$here/build_kernels.py" "$work/ids.cl" 'group or item'
refuse scratch "$here/build_kernels.py" "$work/scratch.cl" 'scratch'
refuse barrier "$here/build_kernels.py" "$work/barrier.cl" 's_barrier'
refuse size128 "$here/build_kernels.py" "$work/size128.cl" '64 x 1 x 1'
refuse nosize "$here/build_kernels.py" "$work/nosize.cl" '64 x 1 x 1'
echo "PASS the kernels are accepted, 8 bad ones are refused"
