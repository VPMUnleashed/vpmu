"""Run the in-memory decoder comparison on two LCD clips per saved ROM set."""
import argparse
import csv
from pathlib import Path
import subprocess
from zipfile import ZipFile


def clips(archive, all_assets=False):
    if all_assets:
        for entry in archive.infolist():
            if entry.filename.endswith(".asset"):
                with archive.open(entry) as stream:
                    if stream.read(8)[4:] == b"ftyp":
                        yield entry
        return
    assets = [i for i in archive.infolist() if "lcd/" in i.filename and
              i.filename.endswith(".asset") and 150000 < i.file_size < 6000000]
    used = set()
    for size in (480000, 1500000):
        for entry in sorted(assets, key=lambda i: abs(i.file_size - size)):
            if entry.CRC in used:
                continue
            with archive.open(entry) as stream:
                if stream.read(8)[4:] != b"ftyp":
                    continue
            used.add(entry.CRC)
            yield entry
            break


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("inventory", type=Path)
    parser.add_argument("host", type=Path)
    parser.add_argument("report", type=Path)
    parser.add_argument("--depth", type=int, default=2, choices=range(1, 9))
    parser.add_argument("--all-for", metavar="SET", help="check every ftyp .asset for one set")
    args = parser.parse_args()
    failures = 0
    with args.inventory.open(encoding="utf-8-sig") as source, args.report.open("x", newline="") as out:
        writer = csv.writer(out)
        writer.writerow(["set", "asset", "crc", "depth", "width", "height", "frames", "compared", "waits", "error"])
        matched = False
        for row in csv.DictReader(source):
            if not row["Save"] or (args.all_for and row["Set"] != args.all_for):
                continue
            matched = True
            with ZipFile(row["RomZip"]) as archive:
                count = 0
                for entry in clips(archive, bool(args.all_for)):
                    test = subprocess.run([args.host.resolve(), str(args.depth)], input=archive.read(entry),
                                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=90)
                    result = test.stdout.decode().strip().split(",")
                    error = ""
                    if test.returncode or len(result) != 5:
                        failures += 1
                        error = test.stderr.decode(errors="replace").strip() or f"exit {test.returncode}"
                        result = [""] * 5
                    writer.writerow([row["Set"], entry.filename, f"{entry.CRC:08x}", args.depth, *result, error])
                    out.flush()
                    print(row["Set"], error or result, flush=True)
                    count += 1
                if not count or (not args.all_for and count != 2):
                    failures += 1
                    print(row["Set"], "insufficient clips")
    if not matched:
        raise SystemExit("No matching saved set")
    if failures:
        raise SystemExit(f"{failures} failures")


if __name__ == "__main__":
    main()
