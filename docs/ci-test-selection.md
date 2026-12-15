# CI test selection

A pull request builds and runs only the tests, benchmarks and black-box checks of the code that it changes. Each push to `main` builds everything and runs all the tests and benchmarks, ASan and TSan included, but runs the black-box checks only when their code changed. The nightly run and a manual run run everything.

## When CI runs all the tests

| Event | Unit tests | Black-box checks | Benchmarks |
| --- | --- | --- | --- |
| Pull request | Only the tests of the changed targets and of the targets that use them (each job builds only these targets) | Only the checks of the changed files | Only the benchmarks of the changed targets |
| Push to `main` | All (full build, also ASan and TSan) | Only the checks of the files that the push changed (compared with the commit before the push) | All (this makes the baseline) |
| Nightly (03:17 UTC) | All | All | All |
| Manual (`workflow_dispatch`) | All | All | All |

A pull request also runs all the tests and all the checks when one of these conditions is true:

- A changed file is in no CMake target and no check claims it. Examples: `CMakeLists.txt` at the top, `cmake/*`, `CMakePresets.json`, `vcpkg.json`, `.github/workflows/*` and `tools/ci_select.py`.
- A submodule was added or removed.
- The script cannot get the base commit or the CMake code model.

Changes to `docs/`, Markdown files and `LICENSE` have no effect. The compiler jobs do not run for them.

## How the selection works

1. Before the configure step, CI makes the CMake file API query `build/<preset>/.cmake/api/v1/query/codemodel-v2`. CMake then writes the code model: each target, its source files, its folder and the targets that it uses.
2. After the configure step, `tools/ci_select.py` gets the files that changed between the base commit of the pull request and the merge commit.
3. The script finds the owners of each changed file:
   - The targets that list the file as a source.
   - Else, the targets of the nearest folder that has targets. In the folder of a library, a file under `tests/` is only part of the test target, and a file under `bench/` is only part of the benchmark target. Thus, test data does not select the tests of other libraries.
4. The affected targets are the owners and all the targets that use the owners, directly or through other targets.
5. The build step builds only the affected targets that can be built (`cmake --build --target`), and the programs of the black-box checks when a check runs. When no target is affected, the build step stops with success. Thus the ASan, TSan, 32-bit, server and benchmark jobs compile only the changed code and the code that uses it.
6. After the build, the script runs again and reads `ctest --show-only=json-v1` and selects each test whose program is an affected target. `ctest --tests-from-file` then runs only these tests. When no test is selected, the test step stops with success.
7. The benchmark job builds and runs only the `*_bench` programs that are affected targets. The comparison with `main` shows only these benchmarks.

## Black-box checks

The black-box checks are the CI steps that check the filesystem, disc image and archive programs with other tools, for example 7-Zip, mtools, ntfs-3g, libewf, libmirage, hdiutil, chkdsk and DISM. They take much time, because each check installs packages and makes images.

`tools/ci_checks.json` gives:

- `programs`: the programs that the checks run, for example `dc_disc_image`.
- `checks`: for each check, the path patterns that the check is for. The patterns use `fnmatch`: `*` agrees with all text, also `/`.

The script selects the checks with these rules:

1. A changed file that a check claims selects that check, if the file changes one of the programs, or if the file is in no target (for example `tools/ntfs_check.py`).
2. A changed file that changes one of the programs and that no check claims selects all the checks. Example: `libs/fs/src/byte_source.cpp` is used by all the readers.
3. A changed file that does not change the programs selects no check. Example: `libs/fs/tests/ntfs_test.cpp`.

Each check step in `.github/workflows/ci.yml` has the condition `steps.select.outputs.check_<name> != 'false'`. On a push to `main` the selection gives only the check outputs. In the nightly and manual runs the output is empty, so the step runs.

## Add a black-box check

1. Add the step to `.github/workflows/ci.yml` with the condition `&& steps.select.outputs.check_<name> != 'false'`. Add the same condition to the steps that restore and save the caches of the check.
2. Add `<name>` to `checks` in `tools/ci_checks.json`, with the source files of the format and the script of the check.
3. If the check runs a new program, add the program to `programs`.

## Run the selection on your computer

```sh
mkdir -p build/dev/.cmake/api/v1/query && touch build/dev/.cmake/api/v1/query/codemodel-v2
cmake --preset dev && cmake --build --preset dev
python3 -I tools/ci_select.py --build build/dev --base origin/main --checks tools/ci_checks.json
ctest --preset dev --tests-from-file build/dev/selected-tests.txt
```

`--tests-from-file` needs CMake 3.29 or later.

## Other repositories

Dub, Air, Keep and Label use `external/core/tools/ci_select.py`. A change of the `external/core` commit is expanded into the files that changed in core, so a core update runs the tests of the core libraries that changed and of the application code that uses them. Changes to `external/core/.github/*` and `external/core/tools/*` have no effect in these repositories, because they change only the CI of core. When the pinned core has no `tools/ci_select.py` yet, these repositories run all the tests.
