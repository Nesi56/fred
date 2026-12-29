#!/usr/bin/env bash
# Sets up Fred on a Raspberry Pi 5 (16 GB) running 64-bit Raspberry Pi OS.
# The internet is needed for this step only. Run it again at any time to update.
#   MODEL=L ./scripts/install-pi.sh    use the larger, more accurate weights
set -euo pipefail
cd "$(dirname "$0")/.."
MODEL=${MODEL:-M}
TARKH_TAG=v2.4.3
TARKH_COMMIT=3c9db33
SHARE=$HOME/.local/share/fred
CONF=$HOME/.config/fred/env
HF=https://huggingface.co/RTorney/Qwen4-35B-A3B-Tarkh-Mobile-v2/resolve/main
WEIGHTS=Qwen4-35B-A3B-Tarkh-v2-$MODEL.tarkh
PLE=qwen4_ple.tarkh
DRAFT=qwen4-35b-dflash2-prexon-v9-tarkh-sel-q4.pack
say() { printf '\n%s\n' "$*"; }
die() { printf '%s\n' "$*" >&2; exit 1; }

