#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the StuffIt reader with real archives from the Info-Mac collection.

The script downloads pinned freeware archives from the Info-Mac mirror of
ftp.funet.fi into a cache folder, and checks their SHA-256 values. Nothing of
these files goes into the repository. "dc_disc_image archive-files" must open
each archive, give the expected format and the expected number of files and
resource forks, and read all of each fork. Each fork of a StuffIt archive has
a CRC (CRC-16, or a CRC-32 in method 15), and the reader refuses a fork whose
CRC is wrong. Thus a correct read of all forks is a check of each decoder.

The archives cover methods 0, 2, 3, 13 and 15, the old format and StuffIt 5,
folders, and the wrappers MacBinary (also with no padding and with other bytes
in the unused header bytes) and BinHex.

Usage: stuffit_check.py DC_DISC_IMAGE CACHE_FOLDER
"""

import hashlib
import pathlib
import subprocess
import sys
import urllib.request

BASE = "https://ftp.funet.fi/pub/mac/"

# Path on the mirror, SHA-256, expected format, files, resource forks, and what the archive checks.
ARCHIVES = [
    ("arcers/unzip101.sit", "ceba1c3f655af025169a7dec22043ab9e7a0b64bf75d54ab0e60faa0c923e150",
     "StuffIt", 7, 3, "methods 0, 2 and 3, folders, MacBinary II"),
    ("arcers/desea10.sit", "8b3b355277dc6ff4dd3d3e29257a5e8e393c79c2590933a7d018d543e4bb443f",
     "StuffIt", 2, 2, "methods 2 and 3"),
    ("arcers/sitdoc.sit", "14e15401c17957f1eac742134cf9c794e6a3d4a73daded2c9311e2ce62dc37ee",
     "StuffIt", 2, 1, "MacBinary with no padding between the forks"),
    ("arcers/autounstuffit151.sit", "8d920797e6f0e0c86722b520def5b564da72ceff7f76790afa12b71488d28edc",
     "StuffIt", 2, 2, "MacBinary with other bytes in the unused header bytes"),
    ("info-mac/cmp/suntar-223.hqx", "34cacfbd7f30f63151fe437bbb1af9ae12c819d5359c257c8d26164c5575c1e6",
     "StuffIt", 9, 4, "method 13 in BinHex"),
    ("info-mac/cmp/mac-binhex-osax-11.hqx", "7644f17ca4951fcf4a986a166df19836d372d40c9495865918df305a0ac85b3c",
     "StuffIt", 10, 10, "method 13, folders"),
    ("info-mac/cmp/a2basic-09.hqx", "d816141f402065424ee8564a963163abaeea9ae13b5b7ca71d54825b5729bf46",
     "StuffIt 5", 1, 0, "method 15 (Arsenic), StuffIt 5"),
    ("info-mac/cmp/folder-flattener-lite-12.hqx", "bede55c35a3a9882396d90da7d2a47ed7f795d7bfc5dac3673dfcbb9fb22b8bc",
     "StuffIt 5", 5, 4, "method 15, StuffIt 5 folders, UTF-8 names"),
    ("info-mac/cmp/stuffIt-commands-osax-55.hqx", "c43ca3a3087fcd17e7df4b888c343c8875527c9f8c575e22170d03d929030d92",
     "StuffIt 5", 3, 3, "StuffIt 5 resource forks"),
]


def sha256(path: pathlib.Path) -> str:
    """Gives the SHA-256 of a file as hexadecimal digits."""
    return hashlib.sha256(path.read_bytes()).hexdigest()


def fetch(cache: pathlib.Path, name: str, digest: str) -> pathlib.Path | None:
    """Gives the cached copy of an archive, and downloads it first when the cache does not have it."""
    path = cache / pathlib.PurePosixPath(name).name
    if path.exists() and sha256(path) == digest:
        return path
    try:
        with urllib.request.urlopen(BASE + name, timeout=60) as response:
            path.write_bytes(response.read())
    except OSError as error:
        print(f"{name}: download failed: {error}")
        return None
    if sha256(path) != digest:
        print(f"{name}: the SHA-256 is not the pinned value")
        path.unlink()
        return None
    return path


def check(tool: str, path: pathlib.Path, form: str, files: int, forks: int) -> bool:
    """Lists and reads an archive with dc_disc_image and compares the format and the counts."""
    out = subprocess.run([tool, "archive-files", str(path)], capture_output=True, check=False)
    if out.returncode != 0:
        print(f"{path.name}: dc_disc_image failed: {out.stderr.decode(errors='replace').strip()}")
        return False
    lines = [line for line in out.stdout.decode("utf-8").split("\n") if line]
    got_form = lines[0].split("\t")[0]
    got_files = sum(1 for line in lines[1:] if line.split("\t")[1] == "f")
    got_forks = sum(1 for line in lines[1:] if line.split("\t")[1] == "r")
    if (got_form, got_files, got_forks) != (form, files, forks):
        print(f"{path.name}: DIFFERENT: {got_form!r}, {got_files} files, {got_forks} resource forks; "
              f"expected {form!r}, {files}, {forks}")
        return False
    print(f"{path.name}: OK ({files} files, {forks} resource forks, all CRCs correct)")
    return True


def main() -> int:
    """Downloads each pinned archive to the cache and checks it."""
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    tool = sys.argv[1]
    cache = pathlib.Path(sys.argv[2])
    cache.mkdir(parents=True, exist_ok=True)
    ok = True
    for name, digest, form, files, forks, what in ARCHIVES:
        print(f"{name}: {what}")
        path = fetch(cache, name, digest)
        ok = path is not None and check(tool, path, form, files, forks) and ok
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
