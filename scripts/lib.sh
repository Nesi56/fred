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
UNCENSORED=uncensored-lora.gguf
DRAFT=qwen4-35b-dflash2-prexon-v9-tarkh-sel-q4.pack
say() { printf '\n%s\n' "$*"; }
die() { printf '%s\n' "$*" >&2; exit 1; }

check_space() {
  case $MODEL in M) need=10;; L) need=14;; XL) need=18;; *) die "MODEL must be M, L or XL";; esac
  mkdir -p "$SHARE"
  if [ ! -f "$SHARE/$PLE" ]; then need=$((need + 6)); fi   # the second file, which all of them share
  if [ ! -f "$SHARE/$WEIGHTS" ]; then
    local free; free=$(df -BG --output=avail "$SHARE" | tail -1 | tr -dc 0-9)
    [ "$free" -ge "$need" ] || die "About $need GB of free space is needed in $SHARE. There is $free GB."
  fi

  if [ "$VISION" = 1 ] && [ ! -f "$SHARE/$EYE" ]; then [ "$(df -BG --output=avail "$SHARE" | tail -1 | tr -dc 0-9)" -ge 1 ] || die "About 1 GB more is needed for pictures."; fi
}

# The engine Fred used before his own: Tarkh v2.4.3, which can also read pictures.
# FRED_ENGINE=tarkh uses it. Everything else here is Fred's own code.
build_tarkh() {
  say "Building the Tarkh engine $TARKH_TAG"
  if [ ! -d "$SHARE/tarkh" ]; then git clone -q --depth 1 --branch "$TARKH_TAG" https://github.com/RubenTorney/tarkh "$SHARE/tarkh"; fi
  got=$(git -C "$SHARE/tarkh" rev-parse HEAD)
  case $got in "$TARKH_COMMIT"*) ;; *) die "Tarkh $TARKH_TAG is not the version Fred was checked with ($got). Stopping.";; esac
  local p changes=("$PWD"/scripts/tarkh-pictures.patch "$PWD"/scripts/tarkh-saves.patch "$PWD"/scripts/tarkh-experts.patch)
  if [ "$(uname -m)" = x86_64 ]; then changes+=("$PWD"/scripts/tarkh-older-computers.patch "$PWD"/scripts/tarkh-reading.patch); fi
  for p in "${changes[@]}"; do
    if git -C "$SHARE/tarkh" apply --check "$p" 2>/dev/null; then
      git -C "$SHARE/tarkh" apply "$p"
      rm -f -- "${SHARE:?}/quanta_core"
    elif ! git -C "$SHARE/tarkh" apply --reverse --check "$p" 2>/dev/null; then die "The change to Tarkh in $p does not fit. Delete $SHARE/tarkh and run this again."; fi
  done
  if [ -x "$SHARE/quanta_core" ]; then return; fi
  echo "This takes several minutes."
  if [ "$(uname -m)" = aarch64 ]; then bash "$SHARE/tarkh/bin/build-linux-arm64.sh" "$SHARE/quanta_core"
  else
    g++ -std=c++20 -O3 -march=native -ffast-math -fno-math-errno -w -pthread "$SHARE/tarkh/quanta_core/main.cpp" -ldl -o "$SHARE/quanta_core.new"
    mv "$SHARE/quanta_core.new" "$SHARE/quanta_core"
  fi
}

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

get_model() {
  fetch "$WEIGHTS"; fetch "$PLE"
  if [ "$VISION" = 1 ]; then fetch "$EYE" "$EYE_HF"; fi   # both engines read pictures with these
  if [ "${FRED_ENGINE:-fred}" = tarkh ]; then
    install -m 644 "models/$UNCENSORED" "$SHARE/$UNCENSORED"
    fetch "$DRAFT"
  fi
}
