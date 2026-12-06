#!/bin/sh
# Starts the TV server. Two things live in the mounted volume so that
# recreating the container costs seconds instead of a ten-minute apt run:
#   /data/bin/ffmpeg.real + /data/bin/lib   a self-contained ffmpeg bundle
#   /data/ffmpeg_enabled                    the admin page's on/off switch
set -e

DATA=/data
BIN=$DATA/bin
mkdir -p "$BIN/lib"

# The container has no shell access, so everything this script does goes to the
# volume and is shown on the admin page. `set -x` is deliberate: a silent early
# exit is exactly what made the first attempts impossible to diagnose.
exec >> "$DATA/start.log" 2>&1
echo "===== start $(date -u +%FT%TZ) ====="
set -x

install_bundle() {
    # apt inside this image is slow and unreliable, so a static binary is pulled
    # with python instead; it lands in the volume and is reused from then on.
    echo "fetching static ffmpeg into the volume" >&2
    python3 /app/bootstrap_ffmpeg.py || echo "ffmpeg bootstrap failed" >&2
}

# Bring the admin page up first: the very first start also installs ffmpeg,
# which takes minutes, and the page should be reachable while that happens.
python3 /app/admin.py --port 8097 &

[ -x "$BIN/ffmpeg.real" ] || install_bundle

# Wrapper the server finds first on PATH: it enforces the admin switch.
cat > "$BIN/ffmpeg" <<'WRAP'
#!/bin/sh
if [ ! -f /data/ffmpeg_enabled ]; then
    echo "ffmpeg disabled through the admin page" >&2
    exit 1
fi
LD_LIBRARY_PATH=/data/bin/lib exec /data/bin/ffmpeg.real "$@"
WRAP
chmod +x "$BIN/ffmpeg"
[ -f "$DATA/ffmpeg_enabled" ] || : > "$DATA/ffmpeg_enabled"

# First run on a fresh machine: give the server a channel table to read.
if [ ! -f "\/channels.txt" ] && [ -f /app/channels.example.txt ]; then
    cp /app/channels.example.txt "\/channels.txt"
    echo "seeded /data/channels.txt from the example" >&2
fi

# Keep the log bounded: one rollover is enough to inspect the previous run.
if [ -f "$DATA/proto.log" ]; then
    size=$(wc -c < "$DATA/proto.log" 2>/dev/null || echo 0)
    if [ "$size" -gt 5242880 ]; then
        mv -f "$DATA/proto.log" "$DATA/proto.log.1"
    fi
fi

cd /app
export PATH="$BIN:$PATH"
export TV_CHANNELS_FILE=/data/channels.txt
export TV_GEOMETRY=160x120
export TV_SCALE=lanczos
export TV_PRE_FILTER=unsharp=5:5:1.0:5:5:0.0,eq=saturation=1.18:contrast=1.04
export TV_AUDIO_LOOKAHEAD_MS=200

exec python3 -m server.tv_server live --channel cctv1 --port 8096 --bind 0.0.0.0
