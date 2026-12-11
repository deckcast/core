#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Makes the model files of tools/stems/models.json for the GitHub release.

For each model:

- kind "copy": downloads the upstream file and checks its size.
- kind "demucs-export": exports the Demucs model with export_demucs_onnx.py.
  The pretrained weights come from the Demucs download server.

Then the script checks the size and the SHA-256 of each file against
models.json, and fails when one is different. Thus the release always has the
files that dc_stems expects. The export gives the same bytes only with the
Python packages of build.python_packages.

It also writes release notes (--notes) with the files, the hashes, the sources
and the licence notes.

Usage: build_models.py [--models tools/stems/models.json] [--only FILE]... [--notes NOTES.md] OUTPUT_DIR
       build_models.py --requirements   (writes the pinned Python packages of the export)
       build_models.py --from-release OUTPUT_DIR   (downloads and checks the published files, for CI;
                                                    exit status 3 when the release does not exist yet)
"""

import argparse
import hashlib
import json
import pathlib
import shutil
import subprocess
import sys
import urllib.error
import urllib.request

HERE = pathlib.Path(__file__).resolve().parent
USER_AGENT = "deckcast-stems-model-build/1 (+https://github.com/deckcast/core)"


def sha256_of(path: pathlib.Path) -> str:
    """Gives the SHA-256 of a file in lowercase hexadecimal."""
    digest = hashlib.sha256()
    with path.open("rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def download(url: str, path: pathlib.Path) -> None:
    """Downloads a URL into a file."""
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(req, timeout=600) as response, path.open("wb") as out:
        shutil.copyfileobj(response, out, 1 << 20)


def build(model: dict, out_dir: pathlib.Path) -> pathlib.Path:
    """Makes one model file in out_dir and gives its path."""
    target = out_dir / model["file"]
    kind = model["build"]["kind"]
    if kind == "copy":
        download(model["upstream"]["url"], target)
        if target.stat().st_size != model["upstream"]["size"]:
            sys.exit(f"{model['file']}: the upstream file has {target.stat().st_size} bytes, "
                     f"not {model['upstream']['size']}")
    elif kind == "demucs-export":
        name = model["build"]["model"]
        subprocess.run([sys.executable, "-I", str(HERE / "export_demucs_onnx.py"), "--model", name, str(out_dir)],
                       check=True)
        made = out_dir / f"{name}.onnx"
        if made != target:
            made.replace(target)
    else:
        sys.exit(f"{model['file']}: unknown build kind {kind}")
    return target


def notes(config: dict) -> str:
    """Gives the release notes of the models."""
    lines = [
        "Model files for `dc_stems` (AI stem separation). `dc_stems` downloads them from this release "
        "and checks the SHA-256 of each file. The workflow `stem-models` made this release from "
        "`tools/stems/models.json`.",
        "",
        "| File | Size | SHA-256 | Source |",
        "| --- | ---: | --- | --- |",
    ]
    for m in config["models"]:
        lines.append(f"| `{m['file']}` | {m['size']:,} | `{m['sha256']}` | {m['upstream']['url']} |")
    lines += [
        "",
        "Credit: HT-Demucs by Alexandre Défossez and Meta AI Research (https://github.com/facebookresearch/demucs). "
        "MDX-Net models by the Ultimate Vocal Remover developers (https://github.com/Anjok07/ultimatevocalremovergui), "
        "architecture by KUIELab.",
        "",
        "Licence: the Demucs code and the UVR code are MIT. The Demucs repository states no licence for the "
        "pretrained weights. The UVR README asks users of its models to honour the MIT licence by giving credit "
        "to UVR and its developers. Read `docs/licensing.md` before you use these files in a commercial product.",
    ]
    return "\n".join(lines) + "\n"


def main() -> int:
    """Makes and checks the model files."""
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("output_dir", type=pathlib.Path, nargs="?")
    parser.add_argument("--models", type=pathlib.Path, default=HERE / "models.json")
    parser.add_argument("--only", action="append", default=[], help="make only this file (can repeat)")
    parser.add_argument("--notes", type=pathlib.Path, help="write the release notes to this file")
    parser.add_argument("--requirements", action="store_true", help="write the pinned Python packages and stop")
    parser.add_argument("--from-release", action="store_true", help="download the published files instead")
    args = parser.parse_args()
    config = json.loads(args.models.read_text(encoding="utf-8"))
    if args.requirements:
        packages = {p for m in config["models"] for p in m["build"].get("python_packages", [])}
        print(" ".join(sorted(packages)))
        return 0
    if args.output_dir is None:
        parser.error("OUTPUT_DIR is required")
    args.output_dir.mkdir(parents=True, exist_ok=True)
    if args.notes:
        args.notes.write_text(notes(config), encoding="utf-8")
    failed = False
    for model in config["models"]:
        if args.only and model["file"] not in args.only:
            continue
        path = args.output_dir / model["file"]
        if args.from_release:
            if path.exists() and path.stat().st_size == model["size"] and sha256_of(path) == model["sha256"]:
                print(f"{model['file']}: already present")
                continue
            try:
                download(config["release_url"] + model["file"], path)
            except urllib.error.HTTPError as e:
                print(f"{model['file']}: the release gave HTTP {e.code}", file=sys.stderr)
                return 3 if e.code == 404 else 1
        else:
            path = build(model, args.output_dir)
        size, digest = path.stat().st_size, sha256_of(path)
        ok = size == model["size"] and digest == model["sha256"]
        print(f"{model['file']}: {size} bytes, sha256 {digest}: {'OK' if ok else 'DIFFERENT from models.json'}")
        failed |= not ok
    if failed:
        print("A file is different from models.json. Do not publish it. If the change is wanted, update "
              "models.json and libs/stems/src/models.cpp.", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
