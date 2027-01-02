#!/usr/bin/env bash
# Runs Fred on a Linux PC, to try him before the Raspberry Pi. Ctrl+C stops him.
# The first run needs the internet and about 20 GB of space. After that it works offline.
#   MODEL=L ./scripts/run-on-pc.sh    the better model; MODEL=M needs less memory but makes more mistakes
#   FRED_CTX=65536 ./scripts/run-on-pc.sh   a shorter context, which uses less disk space
#   FRED_OPEN=0 ./scripts/run-on-pc.sh   the model exactly as published, with its refusals
#   FRED_ENGINE=tarkh ./scripts/run-on-pc.sh   the old engine, which can guess ahead with a small model
# Nothing is started at boot. To remove everything: rm -r ~/.local/share/fred ~/.cache/fred
# Your chats and projects are in the data folder beside the fred program.
set -euo pipefail
cd "$(dirname "$0")/.."
VISION=${VISION:-1}
export FRED_ENGINE=${FRED_ENGINE:-fred} FRED_PORT=${FRED_PORT:-8484} FRED_ENGINE_PORT=${FRED_ENGINE_PORT:-8485} FRED_THREADS=${FRED_THREADS:-auto} FRED_CTX=${FRED_CTX:-1048576}

MODEL=${MODEL:-L}
. scripts/lib.sh
case $FRED_ENGINE in fred | tarkh) ;; *) die "FRED_ENGINE must be fred or tarkh.";; esac

[ "$(uname -s)" = Linux ] || die "This script is for Linux."
[ "$(id -u)" != 0 ] || die "Run this as your normal user. It asks for sudo when it needs it."
case $(uname -m) in
  x86_64) for f in avx2 fma; do grep -qw "$f" /proc/cpuinfo || die "This processor is too old for the model (it has no ${f^^})."; done;;
  aarch64) ;;
  *) die "This needs a 64-bit Intel, AMD or ARM processor.";;
esac
check_space

missing=()
for c in cc g++ make git curl pdftotext unzip; do command -v "$c" >/dev/null || missing+=("$c"); done
if [ ${#missing[@]} -gt 0 ]; then
  say "Missing: ${missing[*]}. Installing them with your package manager, which asks for your password."
  if command -v apt-get >/dev/null; then sudo apt-get update -q; sudo apt-get install -y build-essential git curl poppler-utils unzip
  elif command -v dnf >/dev/null; then sudo dnf install -y gcc gcc-c++ make git curl poppler-utils unzip
  elif command -v pacman >/dev/null; then sudo pacman -S --needed base-devel git curl poppler unzip
  elif command -v zypper >/dev/null; then sudo zypper install -y gcc gcc-c++ make git curl poppler-tools unzip
  else die "Install these yourself, then run this again."; fi
fi

for p in "$FRED_PORT" "$FRED_ENGINE_PORT"; do
  if (exec 3<>"/dev/tcp/127.0.0.1/$p") 2>/dev/null; then die "Port $p is in use. Is Fred already running? Set FRED_PORT and FRED_ENGINE_PORT to use other ports."; fi
done

say "Building Fred"
make
if [ "$FRED_ENGINE" = tarkh ]; then build_tarkh; fi
get_model

export FRED_MODEL=$WEIGHTS FRED_VISION=$VISION FRED_LORA=${FRED_LORA-$UNCENSORED}
start=scripts/fred-engine
if [ "$FRED_ENGINE" = tarkh ]; then start=scripts/tarkh-engine; fi
log=$SHARE/engine.log
engine='' fred=''
# shellcheck disable=SC2317,SC2329
stop() { trap - EXIT INT TERM; for p in $fred $engine; do kill "$p" 2>/dev/null || true; done; wait 2>/dev/null || true; echo; echo "Fred has stopped."; }
trap stop EXIT
trap 'exit 130' INT TERM

free=$(awk '/^MemAvailable/ { printf "%d", $2 / 1048576 }' /proc/meminfo)
case $MODEL in M) wants=9;; XL) wants=16;; *) wants=12;; esac
if [ "$free" -le "$wants" ]; then
  say "Only $free GB of memory is free. This model wants about $wants GB, and what does not fit is read from the disk again for every word, which is several times slower."
  echo "The programs using the most memory right now:"
  ps -eo rss,comm --sort=-rss | awk 'NR > 1 && NR < 7 { printf "  %5.1f GB  %s\n", $1 / 1048576, $2 }'
  echo "Fred takes what is free and gives it back when you open something else, so closing a few of these now will speed him up."
  if [ "$MODEL" != M ]; then echo "Or use the smaller model, which needs about 9 GB but makes more mistakes in code and maths: MODEL=M ./scripts/run-on-pc.sh"; fi
fi
# A laptop that saves power keeps its processor slow.
power=$(powerprofilesctl get 2>/dev/null || true)
case $power in balanced | power-saver) if powerprofilesctl list 2>/dev/null | grep -q performance; then
  say "This computer is set to \"$power\". Fred may write faster after this: powerprofilesctl set performance"; fi;; esac
say "Loading the model. The first time takes a few minutes."
bash "$start" > "$log" 2>&1 &
engine=$!
until curl -fs -o /dev/null "http://127.0.0.1:$FRED_ENGINE_PORT/v1/models"; do
  kill -0 "$engine" 2>/dev/null || { tail -n 15 "$log" >&2; die "The engine stopped. Its messages are above and in $log."; }
  sleep 1
done
grep "not enough free disk space" "$log" || true
./fred &
fred=$!
sleep 1
kill -0 "$fred" 2>/dev/null || die "Fred did not start."
echo "Press Ctrl+C here to stop him."
if [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ] && command -v xdg-open >/dev/null; then setsid -f xdg-open "http://localhost:$FRED_PORT" >/dev/null 2>&1 || true; fi
why=0
wait -n "$engine" "$fred" || why=$?   # "|| " because a plain failure would end this script here, without a word
# Ctrl+C reaches Fred and the engine as well as this script, and they stop quietly, so a
# clean ending or a signal is a normal stop. Anything else means something went wrong.
case $why in 0 | 130 | 143) exit 0;; esac
tail -n 5 "$log" >&2
if [ "$why" = 137 ]; then die "Linux stopped Fred, most likely because the memory ran out. Close other programs and start him again, or use the smaller model: MODEL=M ./scripts/run-on-pc.sh"; fi
die "Fred stopped by himself. The engine's messages are in $log."
