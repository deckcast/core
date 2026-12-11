#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the upstream sources of the dc_stems models for newer versions.

The script reads tools/stems/models.json and checks:

- HT-Demucs: the latest demucs version on PyPI, the model signatures in
  demucs/remote/files.txt of the maintained Demucs repository
  (github.com/adefossez/demucs), and the signature of the model name (for
  example htdemucs.yaml). A new signature is a new pretrained model.
- MDX-Net of Ultimate Vocal Remover: the next file names of the model series,
  for example UVR-MDX-NET-Inst_HQ_4.onnx after UVR-MDX-NET-Inst_HQ_3.onnx, in
  the public model release of UVR.
- Each pinned upstream file: its size. A changed size means that the file was
  replaced at the same URL.

It writes a Markdown report to stdout, or to the file of --report. It needs
only the Python standard library.

Exit status: 0 when nothing is newer, 10 when the report has news, 1 when a
source could not be checked.

Usage: check_model_updates.py [--models tools/stems/models.json] [--report FILE]
"""

import argparse
import json
import pathlib
import re
import sys
import urllib.error
import urllib.request

USER_AGENT = "deckcast-stems-model-check/1 (+https://github.com/deckcast/core)"
DEMUCS_RAW = "https://raw.githubusercontent.com/adefossez/demucs/main/demucs/remote/"
PYPI_DEMUCS = "https://pypi.org/pypi/demucs/json"
TIMEOUT = 60


def request(url: str, method: str = "GET") -> tuple[int, bytes, dict]:
    """Sends a request and gives the status, the body and the headers. Follows redirects."""
    req = urllib.request.Request(url, method=method, headers={"User-Agent": USER_AGENT})
    try:
        with urllib.request.urlopen(req, timeout=TIMEOUT) as response:
            body = response.read() if method == "GET" else b""
            return response.status, body, dict(response.headers)
    except urllib.error.HTTPError as e:
        return e.code, b"", dict(e.headers or {})


def text(url: str) -> str:
    """Gives the body of a URL as text. Raises RuntimeError for a status other than 200."""
    status, body, _ = request(url)
    if status != 200:
        raise RuntimeError(f"{url} gave HTTP {status}")
    return body.decode("utf-8")


def remote_size(url: str) -> int | None:
    """Gives the size of a remote file from a HEAD request, or None when it does not exist."""
    status, _, headers = request(url, "HEAD")
    if status != 200:
        return None
    length = {k.lower(): v for k, v in headers.items()}.get("content-length")
    return int(length) if length is not None else -1


def check_demucs(model: dict, news: list[str], errors: list[str]) -> None:
    """Checks a Demucs model against PyPI and the maintained Demucs repository."""
    up = model["upstream"]
    name = model["build"]["model"]
    try:
        latest = json.loads(text(PYPI_DEMUCS))["info"]["version"]
        if latest != up["demucs_version"]:
            news.append(f"`{model['file']}`: demucs {latest} is on PyPI (the models use {up['demucs_version']}).")
    except (RuntimeError, OSError, ValueError, KeyError) as e:
        errors.append(f"`{model['file']}`: cannot read the demucs version on PyPI: {e}")
    try:
        files = text(DEMUCS_RAW + "files.txt")
        signatures = re.findall(r"^([0-9a-f]{8})-[0-9a-f]{8}\.th$", files, re.MULTILINE)
        new = [s for s in signatures if s not in up["known_signatures"]]
        if new:
            news.append(f"`{model['file']}`: new Demucs model signatures in files.txt: {', '.join(new)}.")
    except (RuntimeError, OSError) as e:
        errors.append(f"`{model['file']}`: cannot read the Demucs files.txt: {e}")
    try:
        yaml = text(DEMUCS_RAW + f"{name}.yaml")
        current = re.findall(r"[0-9a-f]{8}", yaml.split("models:", 1)[-1].split("\n", 1)[0])
        if current and current != [up["signature"]]:
            news.append(f"`{model['file']}`: {name} now uses the signature(s) {', '.join(current)}, "
                        f"not {up['signature']}.")
    except (RuntimeError, OSError) as e:
        errors.append(f"`{model['file']}`: cannot read {name}.yaml: {e}")


def check_series(model: dict, news: list[str], errors: list[str]) -> None:
    """Looks for the next files of a numbered model series next to the pinned upstream URL."""
    up = model["upstream"]
    base = up["url"].rsplit("/", 1)[0] + "/"
    found = []
    for n in range(up["number"] + 1, up["number"] + 4):
        candidate = up["series"].replace("{n}", str(n))
        if candidate in up.get("acknowledged", []):
            continue
        try:
            size = remote_size(base + candidate)
        except OSError as e:
            errors.append(f"`{model['file']}`: cannot check {candidate}: {e}")
            continue
        if size is not None:
            found.append(f"[{candidate}]({base + candidate})")
    if found:
        news.append(f"`{model['file']}`: newer files of the series exist: {', '.join(found)}. "
                    "Check their settings in the UVR model data before you change the preset.")


def check_pinned(model: dict, news: list[str], errors: list[str]) -> None:
    """Checks that the pinned upstream file still has its size."""
    up = model["upstream"]
    try:
        size = remote_size(up["url"])
    except OSError as e:
        errors.append(f"`{model['file']}`: cannot check {up['url']}: {e}")
        return
    if size is None:
        news.append(f"`{model['file']}`: the upstream file {up['url']} is gone.")
    elif size >= 0 and size != up["size"]:
        news.append(f"`{model['file']}`: the upstream file {up['url']} changed size: {size} bytes, "
                    f"not {up['size']}.")


def main() -> int:
    """Checks all models and writes the report."""
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--models", type=pathlib.Path,
                        default=pathlib.Path(__file__).resolve().parent / "models.json")
    parser.add_argument("--report", type=pathlib.Path)
    args = parser.parse_args()
    config = json.loads(args.models.read_text(encoding="utf-8"))
    news: list[str] = []
    errors: list[str] = []
    for model in config["models"]:
        check_pinned(model, news, errors)
        if model["engine"] == "demucs":
            check_demucs(model, news, errors)
        elif "series" in model["upstream"]:
            check_series(model, news, errors)

    lines = ["# Stem separation models: upstream check", ""]
    if news:
        lines += ["Newer or changed upstream models:", ""] + [f"- {n}" for n in news] + [""]
        lines += ["To update: check the licence and the quality of the new model, change "
                  "`tools/stems/models.json` and `libs/stems/src/models.cpp` (a new `release` name), "
                  "and merge. The workflow `stem-models` then publishes the new release.", ""]
    else:
        lines += ["No newer upstream models.", ""]
    if errors:
        lines += ["Sources that could not be checked:", ""] + [f"- {e}" for e in errors] + [""]
    report = "\n".join(lines)
    if args.report:
        args.report.write_text(report, encoding="utf-8")
    else:
        print(report)
    if errors:
        return 1
    return 10 if news else 0


if __name__ == "__main__":
    sys.exit(main())
