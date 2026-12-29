#!/usr/bin/env bash
# One pass of the Linux build inside the build environment image.
# Reads IMAGE, BUILD_CONFIG, CCACHE_DIR, API_ID, API_HASH, RUNTIME_KEY and,
# for a time-limited pass, BUILD_TIMEOUT. Run from the workspace root.
set -euo pipefail

mkdir -p "$CCACHE_DIR"
docker run --rm \
  --cpus=1.9 \
  -u "$(id -u)" \
  -v "$PWD/freshGram:/usr/src/tdesktop" \
  -v "$CCACHE_DIR:/var/cache/ccache" \
  -e CONFIG="$BUILD_CONFIG" \
  -e KEEP_GOING=1 \
  -e CMAKE_BUILD_PARALLEL_LEVEL=2 \
  -e CCACHE_MAXSIZE=3G \
  -e CCACHE_SLOPPINESS=pch_defines,time_macros \
  -e BUILD_TIMEOUT="${BUILD_TIMEOUT:-}" \
  "$IMAGE" \
  env -u CCACHE_DISABLE nice -n 10 /usr/src/tdesktop/Telegram/build/docker/centos_env/build.sh \
  -D CMAKE_CONFIGURATION_TYPES="$BUILD_CONFIG" \
  -D CMAKE_BUILD_TYPE="$BUILD_CONFIG" \
  -D CMAKE_CXX_FLAGS_DEBUG=-g1 \
  -D CMAKE_INSTALL_PREFIX=/usr \
  -D DESKTOP_APP_DISABLE_AUTOUPDATE=ON \
  -D DESKTOP_APP_DISABLE_CRASH_REPORTS=ON \
  -D TDESKTOP_API_ID="$API_ID" \
  -D TDESKTOP_API_HASH="$API_HASH" \
  -D FRESHGRAM_RUNTIME_KEY="$RUNTIME_KEY" 2>&1 | tee -a build.log
