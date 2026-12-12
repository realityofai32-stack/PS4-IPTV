#!/usr/bin/env bash
# V7 Player PS4 hardware test kit - one command (docs/engineering/HARDWARE_TEST_KIT.md).
#
#   scripts/hwtest/v7-testkit.sh                                  make what is missing, offer the USB drive, serve
#   scripts/hwtest/v7-testkit.sh start --usb /media/$USER/STICK   the same with that USB drive
#   scripts/hwtest/v7-testkit.sh collect /media/$USER/STICK       after the round: one report with the results,
#                                                                 the console's requests and its log files
# Other commands: prepare [--only GROUP...] [--open-movies], usb DIR [--lite], serve, check (python3 ... --help).
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$repo"
exec python3 -I "$repo/scripts/hwtest/v7_testkit.py" "$@"
