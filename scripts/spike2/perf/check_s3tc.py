"""Compare generated DXT blocks against the pre-optimization GL bridge."""
from pathlib import Path
import argparse
import subprocess
import tempfile

src = Path(__file__).resolve().parents[3] / "src/spike2"
tools = Path(__file__).resolve().parent

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default="g++")
    parser.add_argument("--ref", default="e67c733")
    parser.add_argument("--scene", type=Path, default=tools / "launch_textures.txt")
    args = parser.parse_args()
    legacy = subprocess.check_output(
        ["git", "show", args.ref + ":src/spike2/spike2_hle_gl.cpp"], cwd=src, text=True)
    begin = legacy.index("void s3tc_decode(")
    end = legacy.index("// SPIKE2_GLCHECK", begin)
    with tempfile.TemporaryDirectory() as temp:
        build = Path(temp)
        (build / "reference_dxt.h").write_text(legacy[begin:end])
        exe = build / "s3tc_check.exe"
        subprocess.run([args.compiler, "-std=c++20", "-O3", "-I" + str(src), "-I" + str(build),
                        str(tools / "s3tc_check.cpp"), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], input=args.scene.read_bytes(), check=True)
