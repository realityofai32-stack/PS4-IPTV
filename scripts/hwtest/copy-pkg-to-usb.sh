#!/usr/bin/env bash
# Copies a checkpoint PKG to a USB stick for the console, proves that the copy ON THE STICK is intact, and ejects it.
#
# Why (2026-11-28, HWDEC-1 install error CE-35659-8, docs/investigation-hwdec-1-ce-35659-8.txt): the PC's system
# log showed the stick was unplugged while the HWDEC-1 package was still being written to it. A file-manager copy
# ends when the data is in the PC's memory; "Safely remove" then writes it out, which can take several seconds. The
# package itself was intact. This script:
#   - checks the checkpoint's PKG against its SHA256SUMS.txt first;
#   - names the copy after its checkpoint (every V7 Player PKG has the same file name, so a later copy silently
#     replaces an earlier one on the stick) and writes it without the read-only mode of the checkpoint folder;
#   - writes "<name>.part", flushes it and only then renames it to .pkg (an interrupted copy never looks complete);
#   - unmounts and mounts the stick again and compares the SHA-256 read back from the stick itself;
#   - unmounts and powers the stick off: once it prints "Safe to unplug", everything is on the stick.
#
# Usage: scripts/hwtest/copy-pkg-to-usb.sh <checkpoint folder> [<stick mount point>]
#   e.g. scripts/hwtest/copy-pkg-to-usb.sh build/checkpoint-v7-hwdec-1
#        scripts/hwtest/copy-pkg-to-usb.sh build/checkpoint-v7-hwdec-1 "/run/media/$USER/16 GB"
# Without a mount point it uses the only drive mounted under /run/media/$USER or /media/$USER.
set -euo pipefail

die() { echo "$*" >&2; exit 1; }
content_id() { dd if="$1" bs=1 skip=64 count=36 status=none 2>/dev/null || true; }

checkpoint="${1:?usage: copy-pkg-to-usb.sh <checkpoint folder> [<stick mount point>]}"
checkpoint="${checkpoint%/}"
usb="${2:-}"
if [[ -z "$usb" ]]; then
    drives=()
    for root in "/run/media/$USER" "/media/$USER"; do
        for d in "$root"/*; do mountpoint -q "$d" 2>/dev/null && drives+=("$d"); done
    done
    (( ${#drives[@]} == 1 )) || die "plug in exactly one USB stick (found ${#drives[@]} mounted under" \
        "/run/media/$USER and /media/$USER), or give its mount point as the second argument"
    usb="${drives[0]}"
fi
usb="${usb%/}"
mountpoint -q "$usb" || die "$usb is not the mount point of a drive"
command -v udisksctl >/dev/null || die "udisksctl is needed to unmount, re-read and eject the stick"
device="$(findmnt -n -o SOURCE --mountpoint "$usb")"
disk="$(lsblk -n -o PKNAME "$device" 2>/dev/null | head -1)"

pkg="$(ls "$checkpoint"/*.pkg 2>/dev/null | head -1 || true)"
[[ -f "$pkg" && -f "$checkpoint/SHA256SUMS.txt" ]] || die "no PKG / SHA256SUMS.txt in $checkpoint"
want="$(awk -v f="$(basename "$pkg")" '$2 == f || $2 == "*" f || $2 == "./" f {print $1}' "$checkpoint/SHA256SUMS.txt")"   # NG6+ manifests name files ./<name>
[[ -n "$want" ]] || die "no checksum for $(basename "$pkg") in $checkpoint/SHA256SUMS.txt"

echo "Checking $pkg ..."
[[ "$(sha256sum "$pkg" | cut -d' ' -f1)" == "$want" ]] \
    || die "the checkpoint's own PKG does not match its SHA256SUMS.txt - do not use it"

name="V7-$(basename "$checkpoint" | sed 's/^checkpoint-v7-//')_$(basename "$pkg")"
dest="$usb/$name"

# other packages of the same app on the stick: the console may list them all as "V7 Player"
cid="$(content_id "$pkg")"
others=()
for f in "$usb"/*.pkg "$usb"/*.PKG; do
    [[ -f "$f" && "$(basename "$f")" != "$name" ]] || continue
    [[ "$(content_id "$f")" == "$cid" ]] && others+=("$f")
done
if (( ${#others[@]} )); then
    echo "The stick also holds other V7 Player packages (the console may show each one as \"V7 Player\"):"
    printf '   %s\n' "${others[@]}"
    answer=n
    if [[ -t 0 ]]; then
        read -r -p "Delete them from the stick? They are only copies; the originals stay in build/. [y/N] " answer
    fi
    if [[ "${answer,,}" == y || "${answer,,}" == yes || "${answer,,}" == e || "${answer,,}" == evet ]]; then
        rm -f -- "${others[@]}"
        echo "   deleted"
    else
        echo "   kept: on the console, install \"$name\""
    fi
fi

size="$(stat -c %s "$pkg")"
free="$(df -B1 --output=avail "$usb" | tail -1 | tr -d ' ')"
(( free > size + 1048576 )) || die "not enough free space on $usb"

echo "Copying to $dest ..."
rm -f -- "$dest.part"
cp --no-preserve=mode,ownership,timestamps -- "$pkg" "$dest.part"
sync -f "$dest.part"
mv -f -- "$dest.part" "$dest"
sync -f "$dest"

echo "Reading it back from the stick (unmount, mount again) ..."
udisksctl unmount --no-user-interaction -b "$device" >/dev/null \
    || die "could not unmount $usb (a window or terminal is using it?). Close it and run this again."
udisksctl mount --no-user-interaction -b "$device" >/dev/null
again="$(findmnt -n -o TARGET --source "$device" | head -1)"
got="$(sha256sum "$again/$name" | cut -d' ' -f1)"
[[ "$got" == "$want" ]] || die "MISMATCH: the copy on the stick is damaged ($got). Use another stick or USB port" \
    "and run this again."
echo "OK: the copy on the stick matches $(basename "$checkpoint")/SHA256SUMS.txt"
echo "    $name  $size bytes  SHA-256 $got"

echo "Ejecting ..."
sync
udisksctl unmount --no-user-interaction -b "$device" >/dev/null \
    || die "could not unmount $again: use Safely remove and wait until it says the drive can be removed"
if [[ -n "$disk" ]] && udisksctl power-off --no-user-interaction -b "/dev/$disk" >/dev/null 2>&1; then
    echo "Safe to unplug (unmounted and powered off)."
else
    echo "Safe to unplug (unmounted)."
fi
echo "On the PS4: Package Installer > $name (installs over the current V7 Player; data is kept)."
