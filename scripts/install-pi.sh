#!/usr/bin/env bash
# Sets up Fred on a Raspberry Pi 5 (16 GB) running 64-bit Raspberry Pi OS.
# The internet is needed for this step only. Run it again at any time to update.
#   MODEL=M ./scripts/install-pi.sh    use smaller weights that need less memory but make more mistakes
#   VISION=0 ./scripts/install-pi.sh   leave out the 0.6 GB that lets Fred see pictures
set -euo pipefail
cd "$(dirname "$0")/.."
MODEL=${MODEL:-L}
VISION=${VISION:-1}
CONF=$HOME/.config/fred/env
. scripts/lib.sh

[ "$(id -u)" != 0 ] || die "Run this as your normal user. It asks for sudo when it needs it."
[ "$(uname -m)" = aarch64 ] || die "This needs a 64-bit Raspberry Pi OS (found $(uname -m))."
mkdir -p "$SHARE" "$HOME/.local/bin" "$(dirname "$CONF")" "$HOME/.config/systemd/user"
check_space

say "Installing build tools, the PDF and zip readers, and sound"
sudo apt-get update -q
sudo apt-get install -yq build-essential git curl python3 poppler-utils unzip alsa-utils

say "Building Fred"
make
make install

# Fred's own engine has no fast path for ARM processors yet, so the Pi still runs the older one.
export FRED_ENGINE=tarkh
build_tarkh
get_model

if [ ! -f "$CONF" ]; then
  cat > "$CONF" <<EOF
# Fred's settings. After a change: systemctl --user restart fred-engine fred
FRED_MODEL=$WEIGHTS
# A change to the model, a file in $SHARE: this one removes most refusals.
# Name your own trained file here instead, or leave it empty for the original model.
FRED_LORA=$UNCENSORED
# Speculative drafting: faster on the original model. Try 0 if a LoRA makes replies slower.
FRED_DRAFT=1
# How sure the drafter must be before it guesses ahead, 0 to 1. Changes the speed, not the answers.
FRED_DRAFT_CONF=0.5
# Seeing pictures: 0 turns it off. More pixels read smaller print but take longer.
FRED_VISION=1
FRED_PICTURE_PIXELS=589824
# Most tokens of conversation the model can see. Close to it, Fred sums up the older part.
# A long chat takes disk space (13 KB a token) and is slower; try 131072 if that bothers you.
FRED_CTX=1048576
# 127.0.0.1 is this Pi only. 0.0.0.0 lets other devices on your network in, with a key.
FRED_HOST=127.0.0.1
FRED_PORT=8484
FRED_ENGINE_PORT=8080
EOF
else sed -i "s/^FRED_MODEL=.*/FRED_MODEL=$WEIGHTS/" "$CONF"; fi

install -m 755 scripts/tarkh-engine "$HOME/.local/bin/fred-engine"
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
sudo loginctl enable-linger "$(id -un)"
systemctl --user daemon-reload
systemctl --user enable fred-engine fred
systemctl --user restart fred-engine fred
say "Done. Open http://localhost:8484 on this Pi. The model takes a little while to load the first time."
"$HOME/.local/bin/fred-say" "Hello, I am Fred." || echo "No sound came out. Check the speaker with: aplay -l"
