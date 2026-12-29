# shellcheck shell=bash
# Shared by the setup scripts: which model files Fred uses, and how to get them.
# The caller sets MODEL and VISION first.
TARKH_TAG=v2.4.3
TARKH_COMMIT=3c9db33
SHARE=$HOME/.local/share/fred
HF=https://huggingface.co/RTorney/Qwen4-35B-A3B-Tarkh-Mobile-v2/resolve/main
WEIGHTS=Qwen4-35B-A3B-Tarkh-v2-$MODEL.tarkh
PLE=qwen4_ple.tarkh
EYE=mmproj-Qwen4-35B-A3B-Q8_0.gguf
EYE_HF=https://huggingface.co/RTorney/Qwen4-35B-A3B-Tarkh-Mobile-GGUF/resolve/main
DRAFT=qwen4-35b-dflash2-prexon-v9-tarkh-sel-q4.pack
say() { printf '\n%s\n' "$*"; }
die() { printf '%s\n' "$*" >&2; exit 1; }

check_space() {
  case $MODEL in M) need=16;; L) need=20;; XL) need=24;; *) die "MODEL must be M, L or XL";; esac
  mkdir -p "$SHARE"
  if [ ! -f "$SHARE/$WEIGHTS" ]; then
    local free; free=$(df -BG --output=avail "$SHARE" | tail -1 | tr -dc 0-9)
    [ "$free" -ge "$need" ] || die "About $need GB of free space is needed in $SHARE. There is $free GB."
  fi

  if [ "$VISION" = 1 ] && [ ! -f "$SHARE/$EYE" ]; then [ "$(df -BG --output=avail "$SHARE" | tail -1 | tr -dc 0-9)" -ge 1 ] || die "About 1 GB more is needed for pictures."; fi
}

