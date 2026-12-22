#!/usr/bin/env bash
set -euo pipefail

DIR="$(cd "$(dirname "$0")" && pwd)"
BIN="$DIR/build/lpf-tower-drm"

if [ ! -x "$BIN" ]; then
    echo "Building $BIN ..."
    make -C "$DIR" drm
fi

export SDL_AUDIODRIVER="${SDL_AUDIODRIVER:-alsa}"
exec "$BIN" "$@"
