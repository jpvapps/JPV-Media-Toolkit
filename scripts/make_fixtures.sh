#!/usr/bin/env bash
# Generates the native test fixtures with the system ffmpeg / openssl.
# These tools are used ONLY to create test media; they are not shipped.
# All footage is SYNTHETIC (test patterns, generated noise, generated tones) -
# none of it is a real dance recording.
#   bash scripts/make_fixtures.sh <dir> [--long]     (--long adds the 30-minute high-motion fixture)
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
D="${1:?usage: make_fixtures.sh <dir> [--long]}"
LONG="${2:-}"
mkdir -p "$D"
cd "$D"
FF="ffmpeg -hide_banner -loglevel error -y"

# "dance-like" synthetic picture: moving test pattern, panning camera, sensor noise
motion() { # $1 seconds $2 w $3 h $4 fps [$5 noise strength, default 10]
  echo "testsrc2=s=$(( $2 * 5 / 4 ))x$(( $3 * 5 / 4 )):r=$4:d=$1,crop=$2:$3:x='($2/8)*(1+sin(t*2.3))':y='($3/8)*(1+cos(t*1.7))',noise=alls=${5:-10}:allf=t,hue=h='t*20'"
}
# music-like audio: 120 BPM pulses over a chord
music() { # $1 seconds
  echo "aevalsrc='0.25*sin(2*PI*220*t)+0.2*sin(2*PI*277*t)+0.2*sin(2*PI*330*t)+0.4*sin(2*PI*60*t)*lt(mod(t,0.5),0.08)':s=48000:c=stereo:d=$1"
}

# --- base media
$FF -f lavfi -i "$(motion 20 1280 720 30)" -f lavfi -i "$(music 20)" -c:v libx264 -preset veryfast -crf 26 -g 60 -c:a aac -b:a 128k -movflags +faststart -metadata title="Fixture" -metadata location="+48.8584+002.2945/" av.mp4
$FF -i av.mp4 -c copy av.mkv
$FF -i av.mp4 -c copy av.mov
$FF -i av.mp4 -c copy -f mpegts av.ts
$FF -f lavfi -i "$(motion 10 640 360 25)" -f lavfi -i "$(music 10)" -c:v mpeg4 -q:v 4 -c:a libmp3lame -b:a 128k av.avi
$FF -f lavfi -i "$(motion 8 640 360 30)" -f lavfi -i "$(music 8)" -c:v libvpx-vp9 -b:v 600k -deadline realtime -cpu-used 8 -c:a libopus -b:a 96k av.webm
# MKV with H.264 + Vorbis + a second (AC3) audio track + subtitles
printf "1\n00:00:01,000 --> 00:00:03,000\nHello\n\n2\n00:00:04,000 --> 00:00:06,000\nDance\n" > subs.srt
$FF -i av.mp4 -f lavfi -i "sine=f=880:d=20:sample_rate=48000" -i subs.srt -map 0:v -map 0:a -map 1:a -map 2:s -c:v copy -c:a:0 libvorbis -b:a:0 128k -c:a:1 ac3 -b:a:1 192k -c:s srt multi.mkv
# rotation metadata (phone held upright)
# phone held upright: displayed rotated 90 degrees clockwise
$FF -display_rotation -90 -i av.mp4 -c copy rot90.mp4
# variable frame rate
$FF -f lavfi -i "$(motion 10 640 360 30)" -vf "setpts='if(lt(mod(N,10),5),N/30,N/30+0.012*mod(N,7))/TB'" -fps_mode vfr -c:v libx264 -preset veryfast -crf 26 -an vfr.mp4
# audio formats
$FF -f lavfi -i "$(music 15)" -c:a pcm_s16le audio.wav
$FF -i audio.wav -c:a libmp3lame -b:a 192k -metadata artist="Fixture Artist" audio.mp3
$FF -i audio.wav -c:a flac audio.flac
$FF -i audio.wav -c:a aac -b:a 160k audio.m4a
# click track for sync tests: a short click at exactly 2.000 s, silence otherwise
$FF -f lavfi -i "aevalsrc='0.9*sin(2*PI*1000*t)*between(t,2,2.01)':s=48000:c=stereo:d=6" -f lavfi -i "color=c=gray:s=320x240:r=30:d=6" -c:v libx264 -preset veryfast -c:a aac -b:a 128k -shortest click.mp4
# cover image
$FF -f lavfi -i "color=c=orange:s=300x300:d=1" -frames:v 1 cover.jpg

# --- recordings "from the same phone" (same encoder settings), index ('moov')
# moved to the END of the file like phones and cameras write it
moov_end() { python3 "$HERE/moov_to_end.py" "$1" "$1.tmp" && mv "$1.tmp" "$1"; }
rec() { # $1 out $2 seconds $3 seed-ish pattern $4 extra x264 opts
  $FF -f lavfi -i "$(motion "$2" 1280 720 30),hue=s=$3" -f lavfi -i "$(music "$2")" -c:v libx264 -preset veryfast -profile:v high -crf 24 -g 30 $4 -c:a aac -b:a 128k "$1"
  moov_end "$1"
}
rec phone_a.mp4 24 1 "-bf 2"
rec phone_ref.mp4 8 0.5 "-bf 2"
rec phone_nob.mp4 20 1 "-bf 0"
rec phone_nob_ref.mp4 6 0.5 "-bf 0"
$FF -f lavfi -i "$(motion 16 1280 720 30)" -f lavfi -i "$(music 16)" -c:v libx265 -preset ultrafast -x265-params log-level=error -tag:v hvc1 -c:a aac -b:a 128k phone_hevc.mp4
$FF -f lavfi -i "$(motion 6 1280 720 30),hue=s=0.4" -f lavfi -i "$(music 6)" -c:v libx265 -preset ultrafast -x265-params log-level=error -tag:v hvc1 -c:a aac -b:a 128k phone_hevc_ref.mp4
moov_end phone_hevc.mp4
moov_end phone_hevc_ref.mp4
# a reference from a DIFFERENT camera (should be rejected)
$FF -f lavfi -i "$(motion 4 640 480 25)" -c:v mpeg4 -an other_camera.mov

# --- shorter high-motion clip for 10 / 20 MB targets (3 minutes)
$FF -f lavfi -i "$(motion 180 1280 720 30)" -f lavfi -i "$(music 180)" -c:v libx264 -preset veryfast -crf 23 -g 60 -c:a aac -b:a 160k dance3min.mp4

if [ "$LONG" = "--long" ]; then
  # 30-minute SYNTHETIC high-motion "dance class" (720p30, panning, noise, colour changes)
  # (lighter sensor noise than the short clips so the fixture stays near 1 GB)
  $FF -f lavfi -i "$(motion 1800 1280 720 30 5)" -f lavfi -i "$(music 1800)" -c:v libx264 -preset ultrafast -crf 26 -g 60 -c:a aac -b:a 160k dance30min.mp4
fi

# --- encrypted / unknown fixtures
openssl enc -aes-256-cbc -pbkdf2 -iter 10000 -salt -pass pass:"correct horse" -in av.mp4 -out av_openssl.bin
openssl enc -aes-128-ctr -nosalt -K 000102030405060708090a0b0c0d0e0f -iv f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff -in av.mp4 -out av_ctr.bin
head -c 3000000 /dev/urandom > random.bin
gzip -c av.mp4 > av.mp4.gz
cp av.mp4 renamed.dat
cp av.mp4 noextension
cp av.mp4 wrongext.avi
echo "fixtures ready in $D"
