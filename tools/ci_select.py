#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Selects the tests and the black-box checks that a pull request must run.

CI runs this script on a pull request after the build. Pushes to main and the
nightly run do not use it: they run all the tests and all the checks.

The script compares the pull request with its base commit and finds the
changed files. It reads the CMake code model (the CMake file API) of the build
folder and finds the targets that each changed file is part of. A target is
affected when it is part of a changed file or when it uses an affected target.
A test is selected when its executable is an affected target.

Rules:
- A changed file that agrees with an --ignore pattern has no effect.
- A changed file that is in no target and that no check claims selects all the
  tests and all the checks (for example CMakeLists.txt at the top, cmake/*,
  vcpkg.json and the CI workflow).
- A change of a submodule commit (for example external/core) is expanded into
  the files that changed in the submodule. The paths get the submodule path
  as a prefix.

Black-box checks (--checks FILE) are the CI steps that check the programs of
the project with other tools. The JSON file gives the programs that the
checks run and, for each check, the path patterns that the check is for:

    {"programs": ["dc_disc_image"],
     "checks": {"ntfs": ["libs/fs/src/ntfs_reader.cpp", "tools/ntfs_check.py"]}}

A changed file that a check claims selects that check. A changed file that
changes a program and that no check claims (for example shared code) selects
all the checks.

Patterns use fnmatch: "*" agrees with all text, also "/".

Outputs (--github-output FILE, in the format of $GITHUB_OUTPUT):
  full=true|false        true when all the tests and checks must run
  tests_file=PATH        the file with the names of the selected tests (only when full=false)
  test_count=N           the number of selected tests
  targets_file=PATH      the file with the names of the affected targets (only when full=false)
  build_targets_file=PATH  the file with the targets to build: the affected targets that can be built, and
                         the programs of the checks when a check runs (only when full=false)
  build_count=N          the number of targets to build
  check_<name>=true|false  one line for each check

Usage:
  ci_select.py --build build/linux-gcc --base BASE_SHA [--head HEAD] [--source .]
               [--checks tools/ci_checks.json] [--ignore PATTERN ...]
               [--out-dir DIR] [--github-output FILE] [--summary FILE]
"""

import argparse
import fnmatch
import json
import os
import pathlib
import subprocess

# The target types that "cmake --build --target" can build.
BUILDABLE = {"EXECUTABLE", "STATIC_LIBRARY", "SHARED_LIBRARY", "MODULE_LIBRARY", "OBJECT_LIBRARY"}

# The workflows do not run for these files (paths-ignore), so they have no effect on the tests.
DEFAULT_IGNORE = ["docs/*", "*/docs/*", "*.md", "LICENSE", "*/LICENSE"]


class FullRun(Exception):
    """Tells that the selection cannot be made, so all the tests and checks must run."""


def git(args, cwd):
    """Runs git in a folder. Gives the standard output as text. Raises FullRun when git fails."""
    result = subprocess.run(["git", *args], cwd=cwd, capture_output=True, text=True)
    if result.returncode != 0:
        raise FullRun(f"git {' '.join(args)} failed: {result.stderr.strip()}")
    return result.stdout


def ensure_commit(folder, sha):
    """Makes sure that a commit is in the repository of a folder. Fetches the commit when it is not."""
    probe = subprocess.run(["git", "cat-file", "-e", f"{sha}^{{commit}}"], cwd=folder, capture_output=True)
    if probe.returncode != 0:
        git(["fetch", "--quiet", "--no-tags", "--depth=1", "origin", sha], folder)


def changed_files(folder, base, head, prefix=""):
    """Gives the paths that changed between two commits. Expands the changes of submodule commits."""
    ensure_commit(folder, base)
    raw = git(["diff", "--raw", "--no-renames", "--no-abbrev", "-z", base, head], folder)
    fields = raw.split("\0")
    paths = []
    i = 0
    while i + 1 < len(fields) and fields[i].startswith(":"):
        meta = fields[i][1:].split()
        path = fields[i + 1]
        i += 2
        old_mode, new_mode, old_sha, new_sha = meta[0], meta[1], meta[2], meta[3]
        if old_mode == "160000" and new_mode == "160000":
            paths.extend(changed_files(folder / path, old_sha, new_sha, f"{prefix}{path}/"))
        elif "160000" in (old_mode, new_mode):
            raise FullRun(f"the submodule {prefix}{path} was added or removed")
        else:
            paths.append(prefix + path)
    return paths


def relative(path, root):
    """Gives a path relative to the source folder, with "/". Gives None when the path is outside it."""
    full = os.path.normpath(os.path.join(root, path))
    rel = os.path.relpath(full, root).replace(os.sep, "/")
    if rel == ".." or rel.startswith("../"):
        return None
    return rel


def load_code_model(build):
    """Reads the targets of the CMake code model. Gives the source folder and a dict from target id to target."""
    reply = pathlib.Path(build) / ".cmake" / "api" / "v1" / "reply"
    indexes = sorted(reply.glob("index-*.json"))
    if not indexes:
        raise FullRun(f"no CMake file API reply in {reply}")
    index = json.loads(indexes[-1].read_text(encoding="utf-8"))
    model_file = next((o["jsonFile"] for o in index["objects"] if o["kind"] == "codemodel"), None)
    if model_file is None:
        raise FullRun("the CMake file API reply has no code model")
    model = json.loads((reply / model_file).read_text(encoding="utf-8"))
    root = model["paths"]["source"]
    targets = {}
    for entry in model["configurations"][0]["targets"]:
        data = json.loads((reply / entry["jsonFile"]).read_text(encoding="utf-8"))
        targets[data["id"]] = data
    return root, targets


class Graph:
    """Keeps the targets of the code model, their files, their folders and the targets that use them."""

    def __init__(self, root, targets):
        """Makes the graph from the targets of the code model."""
        self.names = {tid: t["name"] for tid, t in targets.items()}
        self.types = {tid: t.get("type", "") for tid, t in targets.items()}
        self.files = {}
        self.folders = {}
        self.users = {tid: set() for tid in targets}
        self.artifacts = {}
        for tid, target in targets.items():
            folder = relative(target["paths"]["source"], root)
            if folder not in (None, "."):
                self.folders.setdefault(folder, set()).add(tid)
            for source in target.get("sources", []):
                if source.get("isGenerated"):
                    continue
                path = relative(source["path"], root)
                if path is not None:
                    self.files.setdefault(path, set()).add(tid)
            for dep in target.get("dependencies", []):
                if dep["id"] in self.users:
                    self.users[dep["id"]].add(tid)
            for artifact in target.get("artifacts", []):
                self.artifacts[program_name(artifact["path"])] = tid

    def owners(self, path):
        """Gives the targets that a file is part of: the targets that list it, else the targets of its nearest folder.

        In the folder of a library, a file under tests/ or bench/ is only part of the test or benchmark target.
        """
        if path in self.files:
            return set(self.files[path])
        folder = path
        while "/" in folder:
            folder = folder.rsplit("/", 1)[0]
            if folder in self.folders:
                found = self.folders[folder]
                rest = path[len(folder) + 1:]
                for sub, suffix in (("tests/", "_tests"), ("bench/", "_bench")):
                    if rest.startswith(sub):
                        narrow = {t for t in found if self.names[t].endswith(suffix)}
                        if narrow:
                            return narrow
                return set(found)
        return set()

    def affected(self, starts):
        """Gives the targets in starts and all the targets that use them, directly or through other targets."""
        seen = set(starts)
        todo = list(starts)
        while todo:
            for user in self.users.get(todo.pop(), ()):
                if user not in seen:
                    seen.add(user)
                    todo.append(user)
        return seen


def program_name(path):
    """Gives the name of a program file without its folder and without ".exe", in lower case."""
    name = path.replace("\\", "/").rsplit("/", 1)[-1].lower()
    return name[:-4] if name.endswith(".exe") else name


def list_tests(build):
    """Gives the tests of the build folder as (name, program name) pairs, from ctest --show-only=json-v1."""
    result = subprocess.run(["ctest", "--test-dir", str(build), "--show-only=json-v1"], capture_output=True, text=True)
    if result.returncode != 0:
        raise FullRun(f"ctest --show-only failed: {result.stderr.strip()}")
    tests = []
    for test in json.loads(result.stdout).get("tests", []):
        command = test.get("command") or []
        if command:
            program = program_name(command[0])
        elif test["name"].endswith("_NOT_BUILT"):
            program = test["name"][: -len("_NOT_BUILT")].lower()
        else:
            program = None
        tests.append((test["name"], program))
    return tests


def matches(path, patterns):
    """Tells if a path agrees with one of the fnmatch patterns."""
    return any(fnmatch.fnmatchcase(path, pattern) for pattern in patterns)


def select(args):
    """Makes the selection. Gives a dict with the results. Raises FullRun when all must run."""
    source = pathlib.Path(args.source).resolve()
    ignore = DEFAULT_IGNORE + args.ignore
    manifest = json.loads(pathlib.Path(args.checks).read_text(encoding="utf-8")) if args.checks else {}
    checks = manifest.get("checks", {})

    paths = [p for p in changed_files(source, args.base, args.head) if not matches(p, ignore)]
    root, targets = load_code_model(args.build)
    graph = Graph(root, targets)

    programs = {tid for tid, name in graph.names.items() if name in manifest.get("programs", [])}
    changed_targets = set()
    chosen_checks = set()
    all_checks = False
    for path in paths:
        claimed = {name for name, patterns in checks.items() if matches(path, patterns)}
        owners = graph.owners(path)
        if not owners and not claimed:
            raise FullRun(f"{path} is in no target and no check claims it")
        changed_targets |= owners
        changes_programs = bool(graph.affected(owners) & programs)
        if claimed and (changes_programs or not owners):
            chosen_checks |= claimed
        elif not claimed and changes_programs:
            all_checks = True

    affected = graph.affected(changed_targets)
    affected_names = sorted(graph.names[t] for t in affected)
    check_on = {name: all_checks or name in chosen_checks for name in checks}
    to_build = set(affected)
    if any(check_on.values()):
        to_build |= programs
    build_names = sorted(graph.names[t] for t in to_build if graph.types[t] in BUILDABLE)
    tests = []
    for name, program in list_tests(args.build):
        tid = graph.artifacts.get(program) if program else None
        if tid is None or tid in affected:
            tests.append(name)
    return {
        "paths": paths,
        "targets": affected_names,
        "tests": tests,
        "checks": check_on,
        "build": build_names,
    }


def main():
    """Reads the arguments, makes the selection and writes the outputs."""
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--build", required=True, help="the CMake build folder")
    parser.add_argument("--base", required=True, help="the base commit of the pull request")
    parser.add_argument("--head", default="HEAD", help="the commit to compare (default HEAD)")
    parser.add_argument("--source", default=".", help="the top of the repository (default .)")
    parser.add_argument("--checks", help="the JSON file of the black-box checks")
    parser.add_argument("--ignore", action="append", default=[], help="a pattern of paths that have no effect")
    parser.add_argument("--out-dir", help="the folder for the files of tests and targets (default: the build folder)")
    parser.add_argument("--github-output", help="a file to add the outputs to (for example $GITHUB_OUTPUT)")
    parser.add_argument("--summary", help="a file to add a Markdown summary to (for example $GITHUB_STEP_SUMMARY)")
    args = parser.parse_args()

    manifest = json.loads(pathlib.Path(args.checks).read_text(encoding="utf-8")) if args.checks else {}
    lines = []
    try:
        result = select(args)
    except FullRun as reason:
        lines = ["full=true"] + [f"check_{name}=true" for name in manifest.get("checks", {})]
        text = f"### Test selection\n\nAll the tests and checks run: {reason}.\n"
    else:
        out = pathlib.Path(args.out_dir or args.build)
        out.mkdir(parents=True, exist_ok=True)
        tests_file = out / "selected-tests.txt"
        targets_file = out / "affected-targets.txt"
        tests_file.write_text("".join(f"{t}\n" for t in result["tests"]), encoding="utf-8", newline="\n")
        targets_file.write_text("".join(f"{t}\n" for t in result["targets"]), encoding="utf-8", newline="\n")
        build_file = out / "build-targets.txt"
        build_file.write_text("".join(f"{t}\n" for t in result["build"]), encoding="utf-8", newline="\n")
        lines = ["full=false", f"tests_file={tests_file.resolve().as_posix()}", f"test_count={len(result['tests'])}",
                 f"targets_file={targets_file.resolve().as_posix()}",
                 f"build_targets_file={build_file.resolve().as_posix()}", f"build_count={len(result['build'])}"]
        lines += [f"check_{name}={'true' if on else 'false'}" for name, on in result["checks"].items()]
        on = sorted(name for name, value in result["checks"].items() if value)
        off = sorted(name for name, value in result["checks"].items() if not value)
        text = ("### Test selection\n\n"
                f"{len(result['paths'])} changed files. {len(result['tests'])} tests selected.\n\n"
                f"Affected targets: {', '.join(result['targets']) or 'none'}\n\n")
        if manifest.get("checks"):
            text += f"Checks that run: {', '.join(on) or 'none'}\n\nChecks skipped: {', '.join(off) or 'none'}\n"
    print(text)
    print("\n".join(lines))
    if args.github_output:
        with open(args.github_output, "a", encoding="utf-8") as handle:
            handle.write("\n".join(lines) + "\n")
    if args.summary:
        with open(args.summary, "a", encoding="utf-8") as handle:
            handle.write(text)


if __name__ == "__main__":
    main()
