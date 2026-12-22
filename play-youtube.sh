#!/usr/bin/env bash
set -euo pipefail

DIR="$(cd "$(dirname "$0")" && pwd)"
BIN="$DIR/build/drm-play"

LAYOUT="mirror"
CONNECTORS=""
MODE=""
BEZEL="0,0"
AUDIO=1
IDENTIFY=0
ALIGN=0
LABEL=0
LOOP=0
URL=""

usage() {
    cat <<'EOF'
Usage: ./play-youtube.sh [options] <youtube-url-or-video-file>
Options:
  --identify | --id                    Show huge connector names (DP-1..4) on each monitor
  --align                              Show wall-spanning X-diagonals & circle to calibrate --bezel
  --bezel X,Y                          Bezel gap ratio vs 1 screen (e.g. --bezel 0.25,0.35)
  --label                              Overlay connector name (DP-1..4) in top-left during playback
  --layout mirror|grid|vstack|hstack   4-display layout (default: mirror)
  --connectors DP-2,DP-4,DP-1,DP-3     Output order (default: auto up to 4 connected)
  --mode 720x480|640x480|1280x720      DRM output mode (default: 480p)
  --loop                               Loop playback until Ctrl+C
  --no-audio                           Disable ALSA audio output
EOF
    exit 1
}

while [ $# -gt 0 ]; do
    case "$1" in
        --identify|--id) IDENTIFY=1; shift ;;
        --align)         ALIGN=1; shift ;;
        --bezel)         BEZEL="${2:-0,0}"; shift 2 ;;
        --label)         LABEL=1; shift ;;
        --loop)          LOOP=1; shift ;;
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

if [ "$IDENTIFY" -eq 1 ] || [ "$ALIGN" -eq 1 ]; then
    DRM_ARGS=(--layout "$LAYOUT" --bezel "$BEZEL")
    [ "$IDENTIFY" -eq 1 ] && DRM_ARGS+=(--identify)
    [ "$ALIGN" -eq 1 ] && DRM_ARGS+=(--align)
    [ -n "$CONNECTORS" ] && DRM_ARGS+=(--connectors "$CONNECTORS")
    [ -n "$MODE" ] && DRM_ARGS+=(--mode "$MODE")
    exec "$BIN" "${DRM_ARGS[@]}"
fi

[ -n "$URL" ] || usage

if ! command -v ffmpeg >/dev/null 2>&1; then
    echo "Missing 'ffmpeg'. Install with: sudo apt update && sudo apt install -y ffmpeg" >&2
    exit 1
fi

case "$LAYOUT" in
    grid)   IN_W=960;  IN_H=720  ;;
    vstack) IN_W=480;  IN_H=1440 ;;
    hstack) IN_W=1440; IN_H=360  ;;
    *)      IN_W=640;  IN_H=480  ;;
esac

DRM_ARGS=(--in "${IN_W}x${IN_H}" --layout "$LAYOUT" --bezel "$BEZEL")
[ -n "$CONNECTORS" ] && DRM_ARGS+=(--connectors "$CONNECTORS")
[ -n "$MODE" ] && DRM_ARGS+=(--mode "$MODE")
[ "$LABEL" -eq 1 ] && DRM_ARGS+=(--label)

MEDIA_FILE="$URL"
if [[ "$URL" =~ ^https?:// ]]; then
    if ! command -v yt-dlp >/dev/null 2>&1; then
        echo "Missing 'yt-dlp'." >&2
        exit 1
    fi
    CACHE_DIR="/tmp/lpf-tower-yt"
    mkdir -p "$CACHE_DIR"
    KEY="$(printf '%s' "$URL" | sha1sum | awk '{print $1}')"
    CACHE_FILE="$CACHE_DIR/${KEY}.mkv"

    if [ ! -s "$CACHE_FILE" ]; then
        echo "Fetching via yt-dlp ($(yt-dlp --version)) -> $CACHE_FILE ..."
        rm -f "$CACHE_DIR/${KEY}."*
        yt-dlp --no-playlist \
            -f "bv*[height<=720][vcodec^=avc]+ba/b[height<=720]/bv*[height<=720]+ba/b" \
            --merge-output-format mkv \
            -o "$CACHE_FILE" \
            "$URL"
    else
        echo "Using cached video: $CACHE_FILE"
    fi
    MEDIA_FILE="$CACHE_FILE"
fi

FF_IN=(-hide_banner -loglevel warning -re)
[ "$LOOP" -eq 1 ] && FF_IN+=(-stream_loop -1)
FF_IN+=(-i "$MEDIA_FILE")

FF_OUT=(-map 0:v:0 -vf "scale=${IN_W}:${IN_H}:force_original_aspect_ratio=increase:flags=fast_bilinear,crop=${IN_W}:${IN_H},fps=30" -f rawvideo -pix_fmt bgr0 pipe:1)
if [ "$AUDIO" -eq 1 ]; then
    FF_OUT+=(-map 0:a:0? -f alsa default)
fi

echo "Playing on DRM/KMS (layout=$LAYOUT, bezel=$BEZEL, pipe=${IN_W}x${IN_H}). Press Ctrl+C to stop."
ffmpeg "${FF_IN[@]}" "${FF_OUT[@]}" | "$BIN" "${DRM_ARGS[@]}"
