#!/bin/bash
# license:BSD-3-Clause
# Build the experimental VPMU plugin and app for macOS in a NEW local directory.
set -euo pipefail

if [[ $# != 1 ]]; then
  printf 'Usage: %s <new-build-directory>\n' "$0" >&2
  exit 2
fi
if [[ "$(uname -s)" != Darwin || "$(uname -m)" != arm64 ]]; then
  printf 'The experimental build requires Apple Silicon macOS.\n' >&2
  exit 1
fi
ROOT="$(cd "$(dirname "$0")/../.." && pwd -P)"
PARENT="$(cd "$(dirname "$1")" && pwd -P)"
NAME="$(basename "$1")"
if [[ -z "$NAME" || "$NAME" == . || "$NAME" == .. ]]; then
  printf 'Please provide a new build directory.\n' >&2
  exit 1
fi
WORK="$PARENT/$NAME"
if [[ -e "$WORK" || -L "$WORK" ]]; then
  printf 'Refusing to overwrite an existing path: %s\n' "$WORK" >&2
  exit 1
fi
VPX_FRAMEWORKS="${VPMU_PROC_VPX_FRAMEWORKS:-/Applications/VPinballX_BGFX.app/Contents/Frameworks}"
if [[ "$VPX_FRAMEWORKS" != /* || ! -d "$VPX_FRAMEWORKS" ]]; then
  printf 'Set VPMU_PROC_VPX_FRAMEWORKS to the absolute path of VPX\047s Frameworks directory.\n' >&2
  exit 1
fi
for library in libavutil.61.dylib libswscale.10.dylib libavcodec.63.dylib libavformat.63.dylib; do
  if [[ ! -f "$VPX_FRAMEWORKS/$library" ]]; then
    printf 'VPX is missing FFmpeg 9 library: %s\n' "$VPX_FRAMEWORKS/$library" >&2
    exit 1
  fi
done
command -v git >/dev/null
command -v cmake >/dev/null
mkdir "$WORK"
printf 'Building in %s; the existing VPX installation will not be changed.\n' "$WORK"
printf 'VPMU base commit: '
git -C "$ROOT" rev-parse HEAD
if [[ -n "$(git -C "$ROOT" status --porcelain)" ]]; then
  printf 'Warning: the VPMU source has uncommitted changes; record or commit them to reproduce this build.\n' >&2
fi

"$ROOT/scripts/proc/install-python314-macos.sh" "$WORK/python3.14"
PY="$WORK/python3.14/bin/python3.14"
git clone --no-checkout https://github.com/VPMUnleashed/dynarmic.git "$WORK/dynarmic"
git -C "$WORK/dynarmic" checkout --detach 9b0083fe7188e0fc3c25777dd62df8dc40870389
git -C "$WORK/dynarmic" submodule update --init \
  externals/fmt externals/mcl externals/robin-map externals/xbyak \
  externals/zycore externals/zydis externals/oaknut

cmake -S "$ROOT" -B "$WORK/plugin-build" -G 'Unix Makefiles' \
  -DPLATFORM=macos -DARCH=arm64 -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0 \
  -DSPIKE2_DYNARMIC_DIR="$WORK/dynarmic" -DCGC_DYNARMIC_DIR="$WORK/dynarmic" \
  -DPINMAME_PROC=ON -DPINMAME_SPOOKY=ON -DPINMAME_PROC_MACOS_PYTHON314=ON \
  -DPINMAME_PROC_MACOS_FFMPEG_EXPERIMENT=ON -DPINMAME_PROC_MACOS_GAME_EXPERIMENT=ON \
  -DPINMAME_PROC_MACOS_VPX_FRAMEWORKS="$VPX_FRAMEWORKS" \
  -DPython3_EXECUTABLE="$PY" -DPINMAME_PROC_MACOS_TEST_PYTHON="$PY"
cmake --build "$WORK/plugin-build" --parallel 4 --target vpmu_plugin
cmake --build "$WORK/plugin-build" --parallel 4 --target \
  check_pinproc314_macos check_proc_host_macos check_proc_process_macos \
  check_proc_av_macos check_proc_game_macos check_proc_ffmpeg_path_macos \
  check_proc_runtime_missing_macos check_proc_sync_macos
cmake --build "$WORK/plugin-build" --parallel 4 --target check_proc_vpx_ffmpeg_macos

cmake -S "$ROOT/src/vpmu-app" -B "$WORK/app-build" -G 'Unix Makefiles' \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0 \
  -DVPMU_APP_MACOS_TANK_BUILD=ON -DVPMU_ROMBUILD_TESTS=ON
cmake --build "$WORK/app-build" --parallel 4 --target vpmu_app vpmu_rombuild_tests
mkdir "$WORK/rombuild-test"
env VPMU_TEST_DIR="$WORK/rombuild-test" VPMU_TEST_BIG=0 "$WORK/app-build/Release/vpmu_rombuild_tests"

mkdir -p "$WORK/artifacts/plugins/vpmu"
cp "$WORK/plugin-build/Release/plugin.cfg" "$WORK/plugin-build/Release/plugin-vpmu.dylib" \
  "$WORK/plugin-build/Release/libvpmu.dylib" "$WORK/plugin-build/Release/pinproc.cpython-314-darwin.so" \
  "$WORK/plugin-build/Release/proc_host.py" "$WORK/artifacts/plugins/vpmu/"
/usr/bin/ditto "$WORK/app-build/Release/VPMU.app" "$WORK/artifacts/VPMU.app"

printf '\nBuild complete. Nothing was installed into VPX.\n'
printf 'Staged app and plugin (not a complete installer): %s\n' "$WORK/artifacts"
printf 'Build Python: %s\n' "$WORK/python3.14"
