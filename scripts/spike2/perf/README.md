# Spike 2 performance checks

Base revision e67c733 (VPMU 1.2.16). Use a fresh CMake configure so the Dynarmic patches are checked before the normal release build. These scripts are optional. They target Python 3 and MinGW-w64 on x64 Windows.

## Runtime

* The x64 JIT records guest block descriptors, lengths and checksums in the per-set JIT file beside NVRAM. Later runs check guest bytes before translating those blocks ahead. The first run learns the list. Set VPMU_JITWARM=0 to disable learning and advance translation.
* Win64 decodes up to two pictures ahead by default. The host thread polls for completed pictures and retains presentation timestamps. Set VPMU_VIDEO_AHEAD=0 for synchronous decoding.
* Win64 libpinmame can check a stable lower button change between GL calls once the regular scan is overdue. Coil levels still come from the emulated board. The normal scan handles pulses and bounce. Record and playback disable these extra checks. Set VPMU_RENDER_POLL=0 to disable them manually.
* The A32 decoder construction and software S3TC expansion changes are unconditional. Use an unpatched build for a complete baseline.

## Regression tests

Run from the repository root with g++ on PATH. The two reference builds read source from Git. Use --ref to select another compatible revision.

```powershell
$tools = 'scripts/spike2/perf'
python -B -m unittest discover -s $tools
python "$tools/check_s3tc.py"
python "$tools/build_video_check.py" compare.exe
python "$tools/check_clips.py" inventory.csv ./compare.exe results.csv --depth 2
g++ -std=c++17 -O2 -static -Isrc/libpinmame "$tools/standalone.cpp" -o standalone.exe
```

The texture test checks exact RGBA bytes on generated blocks and times the dimensions in launch_textures.txt. The clip inventory needs Set,RomZip,Save columns with absolute paths. A blank Save skips that row. The host compares the original synchronous clip implementation with the worker using the same H.264 backend. It checks every I420 byte, timestamps, end of stream, pause, repeated seek, rewind and worker shutdown. Archive members are read into memory. Choose a new output CSV each time.

## Input timing

Run standalone.exe from a fresh scratch directory. Use copies of the desired nvram and cfg files in their respective subdirectories. Supply the DLL and its normal runtime dependencies in a separate test directory. Set the three optional output paths before launching. Each trace is buffered and flushed at normal shutdown. A missing footer or dropped events invalidates timing analysis.

```powershell
$env:VPMU_EDGE_STATS = "$PWD/edges.csv"
$env:VPMU_VIDEO_STATS = "$PWD/video.csv"
$env:VPMU_JIT_STATS = "$PWD/jit.csv"
& "$repo/standalone.exe" $absoluteDll $absoluteRomDirectory jaws_102h 56
python "$repo/scripts/spike2/perf/edge_report.py" .
```

Set $repo to the absolute checkout path. The host stimulates switches with a fixed wall-clock schedule including 82 alternating lower button presses. It has no table physics. Check game-on before interpreting misses. The report assumes switch 9 maps to coil 48 and switch 10 to coil 46 unless overridden. A match needs a scan and rising coil within 250 ms. A game-on notification may lag the board state. Compare fresh directories with identical input files and the same tracing settings. The measured interval ends inside the emulator, before VPX physics or scanout. In edge traces audio_dry and audio_resume carry the emulated frame in number and the watermark or gap in samples in state.
