#!/usr/bin/env python3
"""Prepare the small, pinned font subset for binary release packaging.

Run before dpkg-buildpackage (which must remain offline) or from Win64 staging.
Only original unmodified upstream faces are redistributed.
"""
import argparse
import hashlib
from pathlib import Path
import shutil
import tempfile
import urllib.request
import zipfile

ROOT = Path(__file__).resolve().parent.parent
FONTS = {
    "Inter": (
        "https://github.com/rsms/inter/releases/download/v4.1/Inter-4.1.zip",
        "9883fdd4a49d4fb66bd8177ba6625ef9a64aa45899767dde3d36aa425756b11e",
        "LICENSE.txt",
        ("Regular", "Medium", "SemiBold", "Bold", "Italic", "BoldItalic"),
    ),
    "Iosevka": (
        "https://github.com/be5invis/Iosevka/releases/download/v34.9.2/PkgTTF-Iosevka-34.9.2.zip",
        "76620515a293be7f7ea389d2e95c7d88c8ff3bebeb32222a8390867f338ac37a",
        "LICENSE.md",
        ("Regular", "Medium", "SemiBold", "Bold", "Italic", "BoldItalic"),
    ),
}


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def prepare(family, dest, cache):
    url, sha, license_name, styles = FONTS[family]
    # A cached archive is always verified before extraction.
    archive = cache / url.rsplit("/", 1)[-1]
    cache.mkdir(parents=True, exist_ok=True)
    if not archive.is_file() or digest(archive) != sha:
        with tempfile.NamedTemporaryFile(dir=cache, delete=False) as temp:
            temporary = Path(temp.name)
        try:
            print("Fetching", family, flush=True)
            with urllib.request.urlopen(url, timeout=120) as src, temporary.open("wb") as dst:
                shutil.copyfileobj(src, dst)
            if digest(temporary) != sha:
                raise RuntimeError(f"Checksum mismatch for {family}")
            temporary.replace(archive)
        finally:
            temporary.unlink(missing_ok=True)
    dest.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(archive) as z:
        names = z.namelist()
        for style in styles:
            expected = f"{family}-{style}.ttf".lower()
            matches = [n for n in names if n.rsplit("/", 1)[-1].lower() == expected]
            if len(matches) != 1:
                raise RuntimeError(f"{family}: expected one {style} face, got {matches}")
            (dest / f"{family}-{style}.ttf").write_bytes(z.read(matches[0]))
        licenses = [n for n in names if n.rsplit("/", 1)[-1].lower() == license_name.lower()]
        if not licenses:
            # Some Iosevka archives omit the license. Use the pinned
            # upstream copyright notice distributed with this source tree.
            license = ROOT / "packaging" / "fonts" / f"{family}-OFL.txt"
            shutil.copyfile(license, dest / f"{family}-OFL.txt")
        else:
            (dest / f"{family}-OFL.txt").write_bytes(z.read(licenses[0]))
    print(f"Prepared {family} in {dest}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dest", type=Path, default=ROOT / "packaging" / "fonts" / "prepared")
    parser.add_argument("--cache", type=Path, default=ROOT / "packaging" / "fonts" / "cache")
    parser.add_argument("families", nargs="+", choices=tuple(FONTS))
    args = parser.parse_args()
    for family in args.families or tuple(FONTS):
        prepare(family, args.dest, args.cache)


if __name__ == "__main__":
    main()
