#!/usr/bin/env bash
# Trains Fred on a rented Linux machine with an NVIDIA GPU, from a copy of this repository:
#   ./training/train-on-gpu.sh mine.jsonl [options for train_lora.py]
# Cheap checks come first, so a mistake shows up before the 45 GB download. The result is fred-lora.gguf.
set -euo pipefail
die() { printf '%s\n' "$*" >&2; exit 1; }
[ $# -ge 1 ] && [ -f "$1" ] || die "Usage: $0 mine.jsonl"
here=$(cd "$(dirname "$0")" && pwd)
work=${FRED_WORK:-$PWD/fred-training}
data=$(realpath "$1"); shift

python3 "$here/train_lora.py" "$data" --check
[ "$(grep -c '[^[:space:]]' "$data")" -ge 20 ] || die "That is too few to learn from. Aim for a few hundred good ones."
command -v nvidia-smi >/dev/null || die "There is no NVIDIA GPU here."
gpu=$(nvidia-smi --query-gpu=memory.total --format=csv,noheader,nounits | head -1)
ram=$(awk '/^MemTotal/{print int($2/1048576)}' /proc/meminfo)
mkdir -p "$work"; cd "$work"
disk=$(df -BG --output=avail . | tail -1 | tr -dc 0-9)
echo "GPU memory $((gpu / 1024)) GB, memory $ram GB, free disk $disk GB"
[ -d hf ] || [ "$disk" -ge 80 ] || die "About 80 GB of free disk is needed in $work."
[ "$gpu" -ge 40000 ] || echo "Note: under 40 GB of GPU memory, part of the model stays in ordinary memory. This is slower."
[ "$ram" -ge 45 ] || echo "Note: under 48 GB of ordinary memory, loading may fail."

if [ ! -f venv/ready ]; then
  python3 -m pip --version >/dev/null 2>&1 || die "pip is missing. On Ubuntu: apt-get install -y python3-pip python3-venv"
  python3 -m venv venv
  venv/bin/python -m pip install -q uv
  # uv picks the PyTorch build that fits this machine's NVIDIA driver.
  VIRTUAL_ENV=$work/venv venv/bin/uv pip install -q --torch-backend=auto unsloth==2026.12.17 transformers==5.27.1 trl==1.20.0 peft==0.22.0
  venv/bin/python -c 'import sys, torch; sys.exit(not torch.cuda.is_available())' || die "PyTorch cannot use this GPU. Its driver may be too old: rent a machine with a newer CUDA version."
  touch venv/ready
fi
export HF_HOME=$work/hf
venv/bin/python "$here/train_lora.py" "$data" --out "$work/fred" "$@"
venv/bin/python "$here/lora_tarkh.py" convert "$work/fred" -o "$work/fred-lora.gguf"
echo "Copy $work/fred-lora.gguf to your own computer, then delete the rented machine so that you stop paying for it."
