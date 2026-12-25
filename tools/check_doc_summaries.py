#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks that every function in the C++ sources has a /// summary above it.

The check is a text scan, not a compiler parse. It finds lines that start a
function declaration or definition, then looks for a /// comment on the lines
above. Template and attribute lines between the comment and the function are
skipped. Lines inside a function body are not checked.

Usage: check_doc_summaries.py [ROOT]
Exit status: 0 when every function has a summary, 1 when one or more do not.
"""

import pathlib
import re
import sys

SOURCE_SUFFIXES = {".cpp", ".hpp", ".h", ".cc"}

# A function starts with optional specifiers, a return type (or nothing for a
# constructor), a name, and an opening parenthesis. The line must not be a
# statement inside a body, so it must not start with a keyword that begins one.
FUNCTION_START = re.compile(
    r"^\s*"
    r"(?:(?:static|inline|constexpr|virtual|explicit|friend|extern|\[\[nodiscard\]\])\s+)*"
    r"(?:[\w:<>,\*&\s]+?\s+[\*&]*)?"
    r"(?P<name>operator\s*(?:new|delete)(?:\[\])?|operator\(\)|operator[^\s(]+|[A-Za-z_~][\w:~]*(?:<[\w\s,]*>::[\w:~]+)*)"
    r"\s*\((?!\s*\*)"
)
TEST_MACRO = re.compile(r"^\s*(?:TEST|TEST_F|TEST_P|TYPED_TEST)\s*\(")
NOT_A_FUNCTION = re.compile(
    r"^\s*(?::|,|#|//|EXPECT_|ASSERT_|BENCHMARK(?:_\w+)?\s*\(|INSTANTIATE_\w+\s*\(|"
    r"(?:return|if|for|while|switch|case|else|do|throw|co_return|delete|new|using|typedef|"
    r"alignas|static_assert|assert|template|enum|struct|class|namespace)\b)"
)
PREFIX_LINE = re.compile(r"^\s*(?:template\s*<.*>|\[\[.*\]\])\s*$")
RAW_STRING_START = re.compile(r'R"(?P<delimiter>[^(\s]*)\(')


def is_function_start(line: str) -> bool:
    """Tells if a line starts a function declaration or definition."""
    if TEST_MACRO.match(line):
        return True
    if NOT_A_FUNCTION.match(line):
        return False
    stripped = line.strip()
    if "=" in stripped.split("(")[0]:
        return False  # An assignment or a variable with a default value.
    if stripped.endswith(";") and ")" in stripped and "=" in stripped.split(")")[-1] and "default" not in stripped and "delete" not in stripped:
        return False
    match = FUNCTION_START.match(line)
    if not match:
        return False
    return True


def has_summary(lines: list[str], index: int) -> bool:
    """Tells if a /// comment is on the lines above the line at index."""
    i = index - 1
    while i >= 0 and PREFIX_LINE.match(lines[i]):
        i -= 1
    return i >= 0 and lines[i].strip().startswith("///")


def deleted_or_defaulted(line: str) -> bool:
    """Tells if the line declares a deleted special member, which needs no summary."""
    return "= delete" in line


def opens_body(line: str) -> bool:
    """Tells if a line of a signature or of an initialiser list opens the body.

    A brace can also be in a default argument or in a value, for example "options = {},". Such a line ends in the
    middle of a list.
    """
    return "{" in line and not line.rstrip().endswith((",", ")"))


def check_file(path: pathlib.Path) -> list[str]:
    """Gives one problem line for each function in the file that has no summary."""
    problems = []
    lines = path.read_text(encoding="utf-8").splitlines()
    depth = 0  # Brace depth at the start of each line, counting namespaces and classes.
    function_depth = None  # Brace depth inside the current function body, or None.
    pending = False  # True after a function start whose body has not opened yet.
    raw_end = None  # The end of a raw string literal that continues on the next lines, or None.
    for number, line in enumerate(lines, start=1):
        if raw_end is not None:
            # The text of a raw string literal, for example SQL, is not code.
            if raw_end in line:
                raw_end = None
            continue
        raw = RAW_STRING_START.search(line)
        if raw and ")" + raw.group("delimiter") + '"' not in line[raw.end():]:
            raw_end = ")" + raw.group("delimiter") + '"'
        inside_function = function_depth is not None and depth >= function_depth
        if pending:
            # The signature or an initialiser list continues on this line.
            if opens_body(line):
                function_depth = depth + 1
                pending = False
            elif line.rstrip().endswith(";"):
                pending = False
        elif not inside_function and is_function_start(line) and not deleted_or_defaulted(line):
            if not has_summary(lines, number - 1):
                problems.append(f"{path}:{number}: function has no /// summary: {line.strip()}")
            if opens_body(line) and not line.rstrip().endswith(";"):
                function_depth = depth + 1
            elif not line.rstrip().endswith(";"):
                pending = True
        depth += line.count("{") - line.count("}")
        if function_depth is not None and depth < function_depth:
            function_depth = None
    return problems


def main() -> int:
    """Scans the source tree and prints each function that has no summary."""
    root = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else ".")
    problems = []
    for path in sorted(root.rglob("*")):
        if path.suffix in SOURCE_SUFFIXES and "build" not in path.parts and "_deps" not in path.parts:
            problems.extend(check_file(path))
    for problem in problems:
        print(problem)
    print(f"{len(problems)} function(s) without a summary.")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
