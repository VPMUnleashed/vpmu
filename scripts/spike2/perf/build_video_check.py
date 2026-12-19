"""Build a two-decoder comparison host with the reference from a Git revision."""
import argparse
from pathlib import Path
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--ref", default="e67c733")
    parser.add_argument("--compiler", default="g++")
    args = parser.parse_args()
    tools = Path(__file__).resolve().parent
    repo = tools.parents[2]
    src = repo / "src/spike2"
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        for ext in ("cpp", "h"):
            path = f"src/spike2/spike2_video.{ext}"
            data = subprocess.check_output(["git", "show", f"{args.ref}:{path}"], cwd=repo)
            (work / f"reference_video.{ext}").write_bytes(
                data.replace(b'"spike2_video.h"', b'"reference_video.h"'))
        flags = [args.compiler, "-std=c++17", "-O2", "-I" + str(src)]
        obj = work / "legacy.o"
        subprocess.run([*flags, "-Dspike2_clip=reference_clip", "-c",
                        work / "reference_video.cpp", "-o", obj], check=True)
        subprocess.run([*flags, "-static", "-I" + str(work), "-DVIDEO_REFERENCE",
                        tools / "video_check.cpp", src / "spike2_video.cpp",
                        src / "spike2_h264.cpp", obj, "-lole32", "-o", args.output], check=True)


if __name__ == "__main__":
    main()
