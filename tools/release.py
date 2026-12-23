"""Check a local ESP-Iris bundle and prepare a versioned, offline release directory."""
from pathlib import Path
import argparse
import csv
import hashlib
import json
import re
import shutil
import zipfile

ROOT = Path(__file__).resolve().parents[1]


def require(condition, message):
    if not condition:
        raise SystemExit(message)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--tag", help="check the intended Git tag")
    args = cli.parse_args()
    version = (ROOT / "version.txt").read_text().strip()
    require(re.fullmatch(r"(?:0|[1-9]\d*)(?:\.(?:0|[1-9]\d*)){2}", version), "invalid version.txt")
    tag = "v" + version
    require(not args.tag or tag == args.tag, "tag differs from " + tag)
    build = ROOT / "build"
    src = build / "wm100-system-update.irisfw"
    desc = json.loads((build / "project_description.json").read_text())
    require(desc["project_name"] == "wm100" and desc["project_version"] == version, "stale IDF project")
    with (ROOT / "partitions.csv").open() as f:
        partitions = {row[0].strip(): (int(row[3], 0), int(row[4], 0))
                      for row in csv.reader(f) if row and row[0].strip() and not row[0].startswith("#")}
    with zipfile.ZipFile(src) as z:
        manifest = json.loads(z.read("manifest.json"))
        require(manifest["release"] == version, "stale Iris manifest")
        expected = {"partition-table.bin": (build / "partition_table/partition-table.bin", (0x8000, 0x1000)),
                    "ota_0.bin": (build / "wm100.bin", partitions["main_app"]),
                    "ui_apps.bin": (build / "ui_apps.bin", partitions["ui_apps"])}
        require(sorted(z.namelist()) == sorted([*expected, "manifest.json"]), "unexpected package contents")
        require(sorted(c["file"] for c in manifest["components"]) == sorted(expected), "component mismatch")
        for item in manifest["components"]:
            name = item["file"]
            data = z.read(name)
            path, (offset, limit) = expected[name]
            require(item["target_offset"] == offset and item["size"] == len(data) <= limit, "partition mismatch " + name)
            raw = path.read_bytes()
            if name == "partition-table.bin":
                # The system-update preparer pads the 3 KiB table to one flash sector.
                raw = raw.ljust(limit, b"\xff")
            require(item["sha256"] == digest(data) and data == raw, "hash mismatch " + name)
            require(not any(p in data for p in (b"/Users/", b"/home/", b"\\Users\\")), "local path in " + name)
        # First ESP image segment contains esp_app_desc_t after the two headers.
        app = z.read("ota_0.bin")
        require(app[32:36] == bytes.fromhex("3254cdab"), "unknown app descriptor")
        require(app[48:80].split(b"\0")[0] == version.encode(), "binary version mismatch")
        require(app[80:112].split(b"\0")[0] == b"wm100", "wrong project")
        require(app[176:208].hex() == digest((build / "wm100.elf").read_bytes()), "ELF mismatch")
    dst = ROOT / "dist" / tag
    dst.mkdir(exist_ok=True, parents=True)
    fw = dst / f"cutpulse-mosaico-{tag}.irisfw"
    viewer = dst / f"cutpulse-wmj-viewer-{tag}.html"
    shutil.copyfile(src, fw)
    shutil.copyfile(ROOT / "WMJ-离线查看器.html", viewer)
    hashes = "".join(f"{digest(f.read_bytes())}  {f.name}\n" for f in (fw, viewer))
    (dst / "SHA256SUMS").write_text(hashes)
    print(tag, dst)
    print(hashes, end="")


if __name__ == "__main__":
    main()
