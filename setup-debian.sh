#!/usr/bin/env bash
set -euo pipefail

REPO_URL="https://github.com/sen10f/crt-lpf-tower.git"
TARGET_DIR="$HOME/crt-lpf-tower"

echo "=== [1/4] Sync repository ==="
if [ -d "$TARGET_DIR/.git" ]; then
    git -C "$TARGET_DIR" pull --ff-only
else
    git clone "$REPO_URL" "$TARGET_DIR"
fi

echo "=== [2/4] Build SDL2 + 3-CRTC DRM/KMS binaries & smoke test ==="
cd "$TARGET_DIR"
chmod +x run-drm.sh setup-debian.sh
make clean
make smoke

echo "=== [3/4] Audio devices & user groups ==="
echo "Groups: $(id -Gn)"
if command -v aplay >/dev/null 2>&1; then
    aplay -l || true
fi

echo "=== [4/4] DRM/KMS connectors ==="
./build/lpf-tower-drm --list-connectors || true

echo ""
echo "=== DONE ==="
echo "Start 3-CRT DRM/KMS output (auto-detect up to 3 connected ports):"
echo "  cd $TARGET_DIR && ./run-drm.sh"
echo "Or specify exact Top,Mid,Bot connectors:"
echo "  cd $TARGET_DIR && ./run-drm.sh --connectors DP-1,DP-2,DP-3"
