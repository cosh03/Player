#!/bin/bash
# runs on the build host: build-slim with PspSlimToolchain; extra -D args pass through
# Optional settings: untracked builds/psp/local.env (see builds/psp/local.env.example).
ROOT=$(cd "$(dirname "$0")/../.." && pwd); cd "$ROOT"; [ -f builds/psp/local.env ] && . builds/psp/local.env
# toolchain: $PSPDEV, else <workspace>/tc/pspdev (workspace = parent of the repo), else /usr/local/pspdev
W=${PSPURP_WORKSPACE:-$(dirname "$ROOT")}; [ -z "$PSPDEV" ] && [ -d "$W/tc/pspdev" ] && PSPDEV=$W/tc/pspdev
export PSPDEV=${PSPDEV:-/usr/local/pspdev} PATH=${PSPDEV:-/usr/local/pspdev}/bin:$PATH
B=${BUILD_DIR:-build-slim}
cmake -S . -B $B -G Ninja -DCMAKE_TOOLCHAIN_FILE=builds/psp/PspSlimToolchain.cmake -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS_RELEASE="-Os -DNDEBUG" -DCMAKE_C_FLAGS_RELEASE="-Os -DNDEBUG" \
 -DBUILD_SHARED_LIBS=OFF -DPLAYER_BUILD_LIBLCF=OFF \
 -DPLAYER_WITH_FREETYPE=OFF -DPLAYER_WITH_HARFBUZZ=OFF -DPLAYER_WITH_LHASA=OFF -DPLAYER_WITH_NLOHMANN_JSON=OFF \
 -DPLAYER_WITH_MPG123=OFF -DPLAYER_WITH_LIBSNDFILE=ON -DPLAYER_WITH_OGGVORBIS=OFF -DPLAYER_WITH_OPUS=OFF -DPLAYER_WITH_XMP=OFF \
 -DPLAYER_WITH_SPEEXDSP=ON -DPLAYER_WITH_SAMPLERATE=OFF -DPLAYER_AUDIO_RESAMPLER=speexdsp \
 -DPLAYER_WITH_BAEKMUK=OFF -DPLAYER_WITH_WQY=OFF -DPLAYER_WITH_WILDMIDI=OFF -DPLAYER_WITH_FLUIDSYNTH=OFF "$@" > /tmp/$B-cfg.log 2>&1 || { tail -20 /tmp/$B-cfg.log; exit 1; }
cmake --build $B --parallel 10 > /tmp/$B.log 2>&1 || { grep -m10 -E 'error|undefined|cannot find' /tmp/$B.log; exit 1; }
ls -la $B/psp/EBOOT.PBP; psp-size -A $B/psp/easyrpg-player-symbols.elf | grep -E '^\.(text|rodata|data|bss|eh_frame) '
# the import table must be correct (see builds/psp/check-imports.py)
mkdir -p /tmp/chkimp-$B && (cd /tmp/chkimp-$B && unpack-pbp "$ROOT/$B/psp/EBOOT.PBP" >/dev/null) && python3 builds/psp/check-imports.py /tmp/chkimp-$B/DATA.PSP psp-objdump | tail -4
