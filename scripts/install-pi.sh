#!/usr/bin/env bash
# Sets up Fred on a Raspberry Pi 5 (16 GB) running 64-bit Raspberry Pi OS.
# The internet is needed for this step only. Run it again at any time to update.
#   MODEL=M ./scripts/install-pi.sh    use smaller weights that need less memory but make more mistakes
#   VISION=0 ./scripts/install-pi.sh   leave out the 0.6 GB that lets Fred see pictures
set -euo pipefail
cd "$(dirname "$0")/.."
MODEL=${MODEL:-L}
VISION=${VISION:-1}
TARKH_TAG=v2.4.3
TARKH_COMMIT=3c9db33
SHARE=$HOME/.local/share/fred
CONF=$HOME/.config/fred/env
HF=https://huggingface.co/RTorney/Qwen4-35B-A3B-Tarkh-Mobile-v2/resolve/main
WEIGHTS=Qwen4-35B-A3B-Tarkh-v2-$MODEL.tarkh
PLE=qwen4_ple.tarkh
EYE=mmproj-Qwen4-35B-A3B-Q8_0.gguf
EYE_HF=https://huggingface.co/RTorney/Qwen4-35B-A3B-Tarkh-Mobile-GGUF/resolve/main
DRAFT=qwen4-35b-dflash2-prexon-v9-tarkh-sel-q4.pack
say() { printf '\n%s\n' "$*"; }
die() { printf '%s\n' "$*" >&2; exit 1; }

case $MODEL in M) need=16;; L) need=20;; XL) need=24;; *) die "MODEL must be M, L or XL";; esac
[ "$(id -u)" != 0 ] || die "Run this as your normal user. It asks for sudo when it needs it."
[ "$(uname -m)" = aarch64 ] || die "This needs a 64-bit Raspberry Pi OS (found $(uname -m))."
mkdir -p "$SHARE" "$HOME/.local/bin" "$(dirname "$CONF")" "$HOME/.config/systemd/user"
if [ ! -f "$SHARE/$WEIGHTS" ]; then
  free=$(df -BG --output=avail "$SHARE" | tail -1 | tr -dc 0-9)
  [ "$free" -ge "$need" ] || die "About $need GB of free space is needed in $SHARE. There is $free GB."
fi

if [ "$VISION" = 1 ] && [ ! -f "$SHARE/$EYE" ]; then [ "$(df -BG --output=avail "$SHARE" | tail -1 | tr -dc 0-9)" -ge 1 ] || die "About 1 GB more is needed for pictures."; fi

say "Installing build tools, the PDF and zip readers, and sound"
sudo apt-get update -q
sudo apt-get install -yq build-essential git curl python3 poppler-utils unzip alsa-utils

say "Building Fred"
make
make install

say "Building the Tarkh engine $TARKH_TAG"
if [ ! -d "$SHARE/tarkh" ]; then git clone -q --depth 1 --branch "$TARKH_TAG" https://github.com/RubenTorney/tarkh "$SHARE/tarkh"; fi
got=$(git -C "$SHARE/tarkh" rev-parse HEAD)
case $got in "$TARKH_COMMIT"*) ;; *) die "Tarkh $TARKH_TAG is not the version Fred was checked with ($got). Stopping.";; esac
# A small change to Tarkh, so that it does not work through the same picture again for every reply.
if git -C "$SHARE/tarkh" apply --check "$PWD/scripts/tarkh-pictures.patch" 2>/dev/null; then
  git -C "$SHARE/tarkh" apply "$PWD/scripts/tarkh-pictures.patch"
  rm -f -- "${SHARE:?}/quanta_core"
elif ! git -C "$SHARE/tarkh" apply --reverse --check "$PWD/scripts/tarkh-pictures.patch" 2>/dev/null; then die "The change to Tarkh in scripts/tarkh-pictures.patch does not fit. Delete $SHARE/tarkh and run this again."; fi
[ -x "$SHARE/quanta_core" ] || bash "$SHARE/tarkh/bin/build-linux-arm64.sh" "$SHARE/quanta_core"

fetch() { # file, address; resumes if interrupted, then checks the published SHA-256
  local from=${2:-$HF}
  if [ -f "$SHARE/$1" ]; then return; fi
  say "Downloading $1"
  curl -fL --retry 5 -C - -o "$SHARE/$1.part" "$from/$1"
  sum=$(curl -fsI "$from/$1" | tr -d '\r"' | awk 'tolower($1)=="x-linked-etag:"{print $2}')
  if [[ $sum =~ ^[0-9a-f]{64}$ ]]; then
    echo "Checking $1"
    if ! echo "$sum  $SHARE/$1.part" | sha256sum -c --quiet; then
      rm -f -- "${SHARE:?}/${1:?}.part"
      die "$1 was damaged. Run this again."
    fi
  else echo "No checksum was published for $1, so it was not checked."; fi
  mv "$SHARE/$1.part" "$SHARE/$1"
}
fetch "$WEIGHTS"; fetch "$PLE"; fetch "$DRAFT"
if [ "$VISION" = 1 ]; then fetch "$EYE" "$EYE_HF"; fi

if [ ! -f "$CONF" ]; then
  cat > "$CONF" <<EOF
# Fred's settings. After a change: systemctl --user restart fred-engine fred
FRED_MODEL=$WEIGHTS
# Your trained or abliterated change, a file in $SHARE (leave empty for the original model)
FRED_LORA=
# Speculative drafting: faster on the original model. Try 0 if a LoRA makes replies slower.
FRED_DRAFT=1
# How sure the drafter must be before it guesses ahead, 0 to 1. Changes the speed, not the answers.
FRED_DRAFT_CONF=0.5
# Seeing pictures: 0 turns it off. More pixels read smaller print but take longer.
FRED_VISION=1
FRED_PICTURE_PIXELS=589824
# Tokens of conversation the model can see. Larger uses more memory.
FRED_CTX=32768
# 127.0.0.1 is this Pi only. 0.0.0.0 lets other devices on your network in, with a key.
FRED_HOST=127.0.0.1
FRED_PORT=8484
FRED_ENGINE_PORT=8080
EOF
else sed -i "s/^FRED_MODEL=.*/FRED_MODEL=$WEIGHTS/" "$CONF"; fi

install -m 755 scripts/fred-engine "$HOME/.local/bin/fred-engine"
cat > "$HOME/.config/systemd/user/fred-engine.service" <<'EOF'
[Unit]
Description=Fred's language model

[Service]
EnvironmentFile=%h/.config/fred/env
ExecStart=%h/.local/bin/fred-engine
Restart=on-failure
RestartSec=5

[Install]
WantedBy=default.target
EOF
cat > "$HOME/.config/systemd/user/fred.service" <<'EOF'
[Unit]
Description=Fred
Wants=fred-engine.service

[Service]
EnvironmentFile=%h/.config/fred/env
ExecStart=%h/.local/bin/fred
Restart=on-failure

[Install]
WantedBy=default.target
EOF
sudo loginctl enable-linger "$USER"
systemctl --user daemon-reload
systemctl --user enable fred-engine fred
systemctl --user restart fred-engine fred
say "Done. Open http://localhost:8484 on this Pi. The model takes a little while to load the first time."
"$HOME/.local/bin/fred-say" "Hello, I am Fred." || echo "No sound came out. Check the speaker with: aplay -l"
