#!/usr/bin/env bash
set -euo pipefail

DIR="$(cd "$(dirname "$0")" && pwd)"
BIN="$DIR/build/drm-play"

LAYOUT="mirror"
CONNECTORS=""
MODE=""
AUDIO=1
IDENTIFY=0
LABEL=0
URL=""

usage() {
    cat <<'EOF'
Usage: ./play-youtube.sh [options] <youtube-url-or-video-file>
Options:
  --identify | --id                    Show huge connector names (DP-1..4) on each monitor (no URL needed)
  --label                              Overlay connector name (DP-1..4) in top-left during video playback
  --layout mirror|grid|vstack|hstack   4-display layout (default: mirror)
  --connectors DP-1,DP-2,DP-3,DP-4     Output order (default: auto up to 4 connected)
  --mode 720x480|640x480|1280x720      DRM output mode (default: 480p)
  --no-audio                           Disable ALSA audio output
EOF
    exit 1
}

while [ $# -gt 0 ]; do
    case "$1" in
        --identify|--id) IDENTIFY=1; shift ;;
        --label)         LABEL=1; shift ;;
        --layout)        LAYOUT="${2:-}"; shift 2 ;;
        --connectors)    CONNECTORS="${2:-}"; shift 2 ;;
        --mode)          MODE="${2:-}"; shift 2 ;;
        --no-audio)      AUDIO=0; shift ;;
        -h|--help)       usage ;;
        *)               URL="$1"; shift ;;
    esac
done

if [ ! -x "$BIN" ]; then
    echo "Building $BIN ..."
    make -C "$DIR" play
fi

if [ "$IDENTIFY" -eq 1 ]; then
    DRM_ARGS=(--identify)
    [ -n "$CONNECTORS" ] && DRM_ARGS+=(--connectors "$CONNECTORS")
    [ -n "$MODE" ] && DRM_ARGS+=(--mode "$MODE")
    exec "$BIN" "${DRM_ARGS[@]}"
fi

[ -n "$URL" ] || usage

for cmd in ffmpeg; do
    if ! command -v "$cmd" >/dev/null 2>&1; then
        echo "Missing '$cmd'. Install with: sudo apt update && sudo apt install -y ffmpeg yt-dlp" >&2
        exit 1
    fi
done

# Choose pipe decode size matched to layout (keeps 4-screen CPU load light at 480p)
case "$LAYOUT" in
    grid)   IN_W=960;  IN_H=720  ;;
    vstack) IN_W=480;  IN_H=1440 ;;
    hstack) IN_W=1440; IN_H=360  ;;
    *)      IN_W=640;  IN_H=480  ;;
esac

# Resolve YouTube URL via yt-dlp (handles both combined and split video+audio streams)
VURL="$URL"
AURL=""
if [[ "$URL" =~ ^https?:// ]]; then
    if ! command -v yt-dlp >/dev/null 2>&1; then
        echo "Missing 'yt-dlp'. Install with: sudo apt update && sudo apt install -y ffmpeg yt-dlp" >&2
        exit 1
    fi
    echo "Resolving stream via yt-dlp ..."
    mapfile -t URLS < <(yt-dlp --no-playlist -f "bv*[height<=720][vcodec^=avc]+ba/b[height<=720]/bv*[height<=720]+ba/b" -g "$URL")
    if [ "${#URLS[@]}" -eq 0 ]; then
        echo "Failed to resolve stream URL from yt-dlp." >&2
        exit 1
    fi
    VURL="${URLS[0]}"
    if [ "${#URLS[@]}" -ge 2 ]; then
        AURL="${URLS[1]}"
    fi
fi

FF_IN=(-hide_banner -loglevel warning -re)
if [[ "$VURL" =~ ^https?:// ]]; then
    FF_IN+=(-reconnect 1 -reconnect_streamed 1 -reconnect_delay_max 5)
fi
FF_IN+=(-i "$VURL")

if [ -n "$AURL" ] && [ "$AUDIO" -eq 1 ]; then
    FF_IN+=(-reconnect 1 -reconnect_streamed 1 -reconnect_delay_max 5 -i "$AURL")
fi

FF_OUT=(-map 0:v:0 -vf "scale=${IN_W}:${IN_H}:flags=fast_bilinear,fps=30" -f rawvideo -pix_fmt bgr0 pipe:1)
if [ "$AUDIO" -eq 1 ]; then
    if [ -n "$AURL" ]; then
        FF_OUT+=(-map 1:a:0 -f alsa default)
    else
        FF_OUT+=(-map 0:a:0? -f alsa default)
    fi
fi

DRM_ARGS=(--in "${IN_W}x${IN_H}" --layout "$LAYOUT")
[ -n "$CONNECTORS" ] && DRM_ARGS+=(--connectors "$CONNECTORS")
[ -n "$MODE" ] && DRM_ARGS+=(--mode "$MODE")
[ "$LABEL" -eq 1 ] && DRM_ARGS+=(--label)

echo "Playing on DRM/KMS (layout=$LAYOUT, pipe=${IN_W}x${IN_H}). Press Ctrl+C to stop."
ffmpeg "${FF_IN[@]}" "${FF_OUT[@]}" | "$BIN" "${DRM_ARGS[@]}"
