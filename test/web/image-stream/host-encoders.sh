#!/usr/bin/env bash
# Times the host-side encoders ffmpeg offers on the frames of image_stream_bench (#769, docs/IMAGE_STREAMS.md).
#   host-encoders.sh <image_stream_bench executable> <empty work directory>
# One line per size and encoder: wall and CPU milliseconds per frame, and bytes per frame. An encoder ffmpeg does not have,
# or cannot open on this machine, is reported as unavailable: that is a result too. Hardware encoder devices are listed.
set -euo pipefail
bench=$1 work=$2 repeats=10
echo "ENCODER-DEVICES $(ls /dev/nvhost-msenc /dev/v4l2-nvenc /dev/nvidia0 /dev/dri/renderD* 2>/dev/null | tr '\n' ' ')"
if command -v gst-inspect-1.0 >/dev/null; then
    echo "ENCODER-GSTREAMER nvv4l2h264enc: $(gst-inspect-1.0 nvv4l2h264enc >/dev/null 2>&1 && echo present || echo absent)"
fi
command -v ffmpeg >/dev/null || { echo "ENCODER ffmpeg: unavailable (not installed)"; exit 0; }
"$bench" --dump-frames "$work"
ffmpeg -version | sed -n 1p  # reads it all: head would break the pipe under pipefail
for size in 960x720 1920x1080; do
    for encoder in "mjpeg -q:v 4" "libx264 -preset ultrafast -tune zerolatency" "libvpx -deadline realtime -cpu-used 8 -b:v 4M" \
                   "libvpx-vp9 -deadline realtime -cpu-used 8 -row-mt 1 -b:v 4M" "h264_nvenc -preset p1 -tune ull" "h264_v4l2m2m" \
                   "h264_vaapi"; do
        read -r name options <<< "$encoder"
        input=(-f rawvideo -pixel_format rgba -video_size "$size" -framerate 30 -stream_loop $((repeats - 1)) -i "$work/$size.rgba")
        filter=(-pix_fmt yuv420p)
        [[ $name == mjpeg ]] && filter=(-pix_fmt yuvj420p)
        device=()
        if [[ $name == h264_vaapi ]]; then
            device=(-vaapi_device /dev/dri/renderD128)
            filter=(-vf format=nv12,hwupload)
        fi
        output="$work/$size-$name.bin"
        container=h264
        [[ $name == mjpeg ]] && container=mjpeg
        [[ $name == libvpx* ]] && container=ivf
        # shellcheck disable=SC2086 # the options are several words
        if log=$(ffmpeg -hide_banner -nostdin -y -benchmark "${device[@]}" "${input[@]}" "${filter[@]}" -c:v "$name" $options \
                     -f "$container" "$output" 2>&1); then
            frames=$((16 * repeats))
            read -r user system real <<< "$(sed -n 's/^bench: utime=\([0-9.]*\)s stime=\([0-9.]*\)s rtime=\([0-9.]*\)s.*/\1 \2 \3/p' <<< "$log")"
            awk -v s="$size" -v e="$name" -v u="$user" -v y="$system" -v r="$real" -v n="$frames" -v b="$(wc -c < "$output")" \
                'BEGIN { printf "ENCODER %s %s: wall %.2f ms/frame, cpu %.2f ms/frame, %d bytes/frame\n", s, e, r * 1000 / n, (u + y) * 1000 / n, b / n }'
        else
            echo "ENCODER $size $name: unavailable ($(tail -n 1 <<< "$log"))"
        fi
    done
done
