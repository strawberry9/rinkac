#!/bin/sh
# film.sh -- makes a video of the show, to play on a TV.
#
#     ./film.sh fireworks             video/fireworks.mp4, the usual length
#     ./film.sh fireworks 60          a minute of it
#     ./film.sh fireworks 60 a.mp4    the same, by another name
#
# 1920 by 1080, 60 pictures a second, H.264 in an .mp4, at the best
# quality whatever the card's speed. It needs ffmpeg.
#
#     SONG=a.m4a CREDIT='Who - What' ./film.sh fireworks
#
# puts a song under it, which fades out toward the end, and a line of text
# over the first seconds. SONG is a path from this folder, or a full one.
# Either can be left out. Without a song the sound
# track is silent: some players will not take a video that has none.
set -e
cd "$(dirname "$0")"
name=$1
case $name in
    fireworks) length=179 ;;    # the whole show
    *) echo "usage: ./film.sh fireworks [SECONDS [FILE.mp4]]" >&2; exit 1 ;;
esac
length=${2:-$length}
case $length in ''|*[!0-9]*) echo "film.sh: a whole number of seconds, not '$length'" >&2; exit 1 ;; esac
[ "$length" -ge 5 ] || { echo "film.sh: five seconds or more" >&2; exit 1; }
[ -x "./$name" ] || { echo "film.sh: build it first: rinkac -glibc -l:libSDL2-2.0.so.0 -l:libGL.so.1 -o $name $name.rkc" >&2; exit 1; }
file=${3:-video/$name.mp4}
mkdir -p "$(dirname "$file")"
if [ -n "$SONG" ]; then
    [ -f "$SONG" ] || { echo "film.sh: no such song: $SONG" >&2; exit 1; }
    fade=8
    [ "$length" -ge 24 ] || fade=2
    set -- -i "$SONG" -af "apad,afade=t=out:st=$((length - fade)):d=$fade"
else
    set -- -f lavfi -i anullsrc=r=48000:cl=stereo
fi
text=
if [ -n "$CREDIT" ]; then
    # What means something to ffmpeg gets a \: first in the option, then in
    # the list of filters.
    line=$(printf %s "$CREDIT" | sed "s/[\\\\':]/\\\\&/g; s/[\\\\',;[]/\\\\&/g; s/]/\\\\&/g")
    text="drawtext=expansion=none:font=Sans:fontsize=44:fontcolor=white:shadowcolor=black@0.6:shadowx=2:shadowy=2:x=(w-tw)/2:y=h-130:enable='lt(t,9)':alpha='clip(min((t-1)/1.5,(9-t)/1.5),0,1)':text=$line,"
fi
"./$name" film "$length" | ffmpeg -hide_banner -loglevel error -y \
    -f rawvideo -pix_fmt rgba -s 1920x1080 -r 60 -i - \
    "$@" -map 0:v -map 1:a -t "$length" \
    -vf "vflip,scale=out_color_matrix=bt709:out_range=tv,format=yuv420p,${text}fade=t=in:d=1,fade=t=out:st=$((length - 3)):d=3" \
    -c:v libx264 -preset "${PRESET:-veryfast}" -crf 18 -maxrate 24M -bufsize 30M -profile:v high -level 4.2 -g 60 \
    -colorspace bt709 -color_primaries bt709 -color_trc bt709 -color_range tv \
    -c:a aac -ar 48000 -b:a 192k -movflags +faststart "$file"
ls -lh "$file" | awk '{ print $9 ": " $5 }'
