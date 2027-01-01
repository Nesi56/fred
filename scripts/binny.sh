#!/usr/bin/env bash
# Connects Binny, a workbench for taking programs apart (https://github.com/openbin-ai/binny),
# to Fred: Binny brings the tools and Fred does the thinking. Start Fred first.
#   ./scripts/binny.sh            starts Binny and opens it in your browser
#   ./scripts/binny.sh FOLDER     the same, with a folder of source or decompiled code open
#   BINNY_PORT=9000 ./scripts/binny.sh   on another port
# Ctrl+C stops Binny and leaves Fred running. To remove it, with its settings and all it found:
#   rm -r ~/.local/share/fred/binny* ~/.local/share/binny ~/.local/share/openbin ~/.config/binny
# Binny is a program of its own, under the AGPL. None of its code is in Fred.
set -euo pipefail
folder=
if [ $# -gt 0 ]; then
  if [ ! -d "$1" ]; then echo "$1 is not a folder. To take a program apart, start Binny without it and choose Open file on its page." >&2; exit 1; fi
  folder=$(cd -- "$1" && pwd)
fi
cd "$(dirname "$0")/.."
MODEL=${MODEL:-L} VISION=0
. scripts/lib.sh

# This version was read and tried with Fred. The sums are of the archives its makers publish,
# and the programs inside are byte for byte what their public source makes.
BINNY_TAG=v0.1.0-beta.19
case "$(uname -s) $(uname -m)" in
  "Linux x86_64") kind=linux-amd64 sum=47301c4b5bceb4fdd3f71ed7bd56180fcbb639c24a12689c205ab64596e53101;;
  "Linux aarch64") kind=linux-arm64 sum=b003567013980b5b03baf18cf59daaacd8fdb0c40c20507850eee5f81bdf38b6;;
  *) die "This needs Linux on a 64-bit Intel, AMD or ARM processor.";;
esac
binny=${BINNY_BIN:-$SHARE/binny-$BINNY_TAG}
at=http://127.0.0.1:${BINNY_PORT:-8899}
brain=http://127.0.0.1:${FRED_ENGINE_PORT:-8485}/v1

show() {
  echo "Binny is at $at"
  if [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ] && command -v xdg-open >/dev/null; then setsid -f xdg-open "$at" >/dev/null 2>&1 || true; fi
}
ask() { curl -fsS -m 10 "$@"; }

ask -o /dev/null "$brain/models" 2>/dev/null || die "Fred is not running, and Binny needs him to think. In another terminal: ./scripts/run-on-pc.sh"
if ask "$at/api/version" >/dev/null 2>&1; then
  if [ -n "$folder" ]; then die "Binny is already running, and it can only open a folder when it starts. Stop it with Ctrl+C in its terminal, then run this again."; fi
  say "Binny is already running."; show; exit 0
fi

if [ ! -x "$binny" ]; then
  say "Downloading Binny $BINNY_TAG"
  mkdir -p "$SHARE"
  got=$(mktemp -d "$SHARE/binny.XXXXXX")
  trap 'rm -rf -- "$got"' EXIT
  curl -fL --retry 5 -o "$got/archive" "${BINNY_FROM:-https://github.com/openbin-ai/binny/releases/download/$BINNY_TAG}/binny-$kind.tar.gz"
  echo "$sum  $got/archive" | sha256sum -c --quiet 2>/dev/null || die "What was downloaded is not the Binny that was checked with Fred, so it was not kept."
  tar -xzOf "$got/archive" "binny-$kind/binny" > "$got/binny"
  chmod 755 "$got/binny"
  mv "$got/binny" "$binny"
  rm -rf -- "$got"
  trap - EXIT
fi

# What Binny can do with a compiled program depends on Docker. A folder of code needs none of it.
ghidra="to take a compiled program apart. Folders of code work without it."
sandbox=openbin/binny-extract:3
if [ "$kind" != linux-amd64 ]; then
  say "Binny's copy of Ghidra is made for Intel and AMD processors only, so on this computer Binny reads folders of code and cannot take a compiled program apart."
elif ! command -v docker >/dev/null; then
  say "Docker is not installed, and Binny needs it $ghidra"
  echo "https://docs.docker.com/engine/install/"
elif ! docker info >/dev/null 2>&1; then
  say "Docker does not answer, and Binny needs it $ghidra"
  echo "Either it is not started, or your user is not in the docker group."
elif ! docker image inspect "$sandbox" >/dev/null 2>&1; then
  say "Binny has no sandbox yet, the walled-off place where Fred can run a small script to check a result. Without it he works everything out in his head, which takes much longer. To make it, once:"
  echo "docker build -t $sandbox https://github.com/openbin-ai/binny.git#$BINNY_TAG:sandbox"
fi

args=(--serve --serve-addr "${at#http://}")
if [ -n "$folder" ]; then args+=(--serve-dir "$folder"); fi
"$binny" "${args[@]}" &
run=$!
# shellcheck disable=SC2317,SC2329
stop() { trap - EXIT INT TERM; kill "$run" 2>/dev/null || true; wait 2>/dev/null || true; echo; echo "Binny has stopped. Fred is still running."; }
trap stop EXIT
trap 'exit 130' INT TERM
for _ in $(seq 1 50); do
  if ask "$at/api/version" >/dev/null 2>&1; then break; fi
  kill -0 "$run" 2>/dev/null || die "Binny did not start."
  sleep 0.2
done

# Fred is added beside the models you have set up in Binny. He is chosen the first time only:
# after that, the model is whatever you picked there last.
known=$(ask "$at/api/config")
if ! grep -qF "\"id\":\"fred\",\"kind\":\"openai\",\"baseURL\":\"$brain\"" <<< "$known"; then
  ask -o /dev/null "$at/api/provider" -d "{\"id\":\"fred\",\"kind\":\"openai\",\"baseURL\":\"$brain\",\"models\":[\"Fred\"]}"
  if ! grep -qF '"id":"fred"' <<< "$known"; then ask -o /dev/null "$at/api/prefs" -d '{"providerId":"fred","model":"Fred"}'; fi
  say "Binny now thinks with Fred."
fi
show
echo "Press Ctrl+C here to stop it."
why=0
wait "$run" || why=$?
case $why in 0 | 130 | 143) exit 0;; esac
die "Binny stopped by itself."
