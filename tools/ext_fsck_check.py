#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the ext2, ext3 and ext4 consistency check against the volumes and e2fsck of Linux.

mke2fs makes ext2, ext3 and ext4 volumes (ext4 also with blocks of 1024 bytes,
and without metadata checksums). The ext4 driver of the kernel fills them
through a loop mount (this needs sudo and losetup): folders, a folder with
2000 names (a hashed folder), deletes, extended attributes in the inode and in
an attribute block, a hard link, symbolic links, a sparse file and files that
grow in turns. When the kernel cannot mount the volume, mke2fs -d writes the
same tree, without the deletes.

Each volume must be clean with no warning for "dc_disc_image check", and
"e2fsck -fn" must also give it as clean.

Then debugfs damages copies of each volume in known ways. The check must give
the code of each damage, and e2fsck -fn must also find an error in the copy
(exit code not 0, or for a descriptor checksum its notice), so that both tools
agree. Then "dc_disc_image repair --yes" repairs each copy: the check must
give the repaired copy as clean with no warning, and e2fsck -fn must also give
it as clean.

Usage: ext_fsck_check.py DC_DISC_IMAGE WORK_FOLDER
"""

import json
import os
import pathlib
import shutil
import subprocess
import sys

VOLUMES = [
    # (name, mke2fs type, block bytes, extra mke2fs arguments)
    ("ext2", "ext2", 4096, []),
    ("ext3", "ext3", 4096, []),
    ("ext4", "ext4", 4096, []),
    ("ext4k1", "ext4", 1024, []),
    ("ext4nocsum", "ext4", 4096, ["-O", "^metadata_csum,^64bit"]),
]

VOLUME_BYTES = 96 << 20


def run(args: list, **kw) -> subprocess.CompletedProcess:
    """Runs a command and stops the script when it fails."""
    return subprocess.run(args, check=True, capture_output=True, **kw)


def check(tool: str, image: pathlib.Path) -> dict:
    """Runs the check and gives its JSON report."""
    out = subprocess.run([tool, "check", str(image), "--json"], capture_output=True, check=False)
    if out.returncode not in (0, 4):
        raise RuntimeError(f"dc_disc_image check failed ({out.returncode}): {out.stderr.decode(errors='replace')}")
    return json.loads(out.stdout)


# e2fsck -fn gives these kinds of damage with exit code 0 (it shows them as "IGNORED"); the check gives them as
# problems.
E2FSCK_NOTICES = {
    "group-checksum": "checksum is",
}


def repair(tool: str, image: pathlib.Path) -> tuple:
    """Runs the repair and gives its exit code and its JSON report."""
    out = subprocess.run([tool, "repair", str(image), "--yes", "--json"], capture_output=True, check=False)
    if out.returncode not in (0, 4):
        raise RuntimeError(f"dc_disc_image repair failed ({out.returncode}): {out.stderr.decode(errors='replace')}")
    return out.returncode, json.loads(out.stdout)


def e2fsck_errors(image: pathlib.Path) -> str:
    """Runs e2fsck -fn and gives its output when it finds an error, else an empty string."""
    out = subprocess.run(["e2fsck", "-fn", str(image)], capture_output=True, check=False)
    return out.stdout.decode(errors="replace") if out.returncode != 0 else ""


def e2fsck_finds_errors(image: pathlib.Path, what: str = "") -> bool:
    """Runs e2fsck -fn, which does not write, and tells if it found an error (or the notice of the damage)."""
    out = subprocess.run(["e2fsck", "-fn", str(image)], capture_output=True, check=False)
    notice = E2FSCK_NOTICES.get(what)
    return out.returncode != 0 or (notice is not None and notice in out.stdout.decode(errors="replace"))


def debugfs(image: pathlib.Path, *commands: str, write: bool = False) -> str:
    """Runs debugfs commands on a volume and gives their output."""
    args = ["debugfs"] + (["-w"] if write else []) + ["-f", "-", str(image)]
    return run(args, input=("\n".join(commands) + "\n").encode()).stdout.decode(errors="replace")


def fill(root: pathlib.Path, block: int, deletes: bool) -> None:
    """Writes the tree of files, through the mount or into the folder for mke2fs -d."""
    sub = root / "Folder A" / "Sub folder"
    sub.mkdir(parents=True)
    (sub / "random.bin").write_bytes(os.urandom(3 << 20))
    (root / "small.txt").write_text("a small file\n")
    many = root / "many"
    many.mkdir()
    for i in range(2000):
        (many / f"file number {i} with a long name.txt").write_text(f"file {i}\n")
    if deletes:
        for i in range(0, 2000, 3):
            (many / f"file number {i} with a long name.txt").unlink()
    with open(root / "sparse.bin", "wb") as f:
        f.seek(30 << 20)
        f.write(b"end")
    os.link(root / "small.txt", root / "Folder A" / "hard link.txt")
    os.symlink("small.txt", root / "symlink")
    os.symlink("Folder A/Sub folder/" + "x" * 90, root / "long symlink")
    for name in ("frag1.bin", "frag2.bin"):
        (root / name).touch()
    for _ in range(30):
        for name in ("frag1.bin", "frag2.bin"):
            with open(root / name, "ab") as f:
                f.write(os.urandom(block))
                f.flush()
                os.fsync(f.fileno())
    xattr = root / "Folder A" / "attributes.txt"
    xattr.write_text("extended attributes\n")
    try:
        os.setxattr(xattr, "user.small", b"in the inode")
        os.setxattr(xattr, "user.large", os.urandom(min(block // 2, 1500)).hex().encode()[: min(block // 2, 900)])
    except OSError:
        pass


def make_volume(work: pathlib.Path, name: str, kind: str, block: int, extra: list) -> pathlib.Path:
    """Makes and fills a volume, through the kernel driver when it can, else with mke2fs -d."""
    image = work / f"{name}.img"
    with open(image, "wb") as f:
        f.truncate(VOLUME_BYTES)
    run(["mke2fs", "-q", "-F", "-t", kind, "-b", str(block), "-L", name, *extra, str(image)])
    mount = work / f"mnt-{name}"
    mount.mkdir()
    ids = f"{os.getuid()}:{os.getgid()}"
    mounted = subprocess.run(["sudo", "mount", "-o", "loop", str(image), str(mount)], capture_output=True, check=False)
    if mounted.returncode == 0:
        try:
            run(["sudo", "chown", ids, str(mount)])
            fill(mount, block, True)
        finally:
            run(["sudo", "umount", str(mount)])
        return image
    print(f"{name}: the kernel cannot mount the volume, so mke2fs -d writes the files")
    fill(mount, block, False)
    run(["mke2fs", "-q", "-F", "-t", kind, "-b", str(block), "-L", name, *extra, "-d", str(mount), str(image)])
    return image


def inode_of(image: pathlib.Path, path: str) -> int:
    """Gives the inode number of a path."""
    out = debugfs(image, f'stat "{path}"')
    return int(out.split("Inode:")[1].split()[0])


def first_block(image: pathlib.Path, path: str) -> int:
    """Gives the first data block of a file."""
    return int(debugfs(image, f'bmap "{path}" 0').strip().splitlines()[-1])


def free_block(image: pathlib.Path) -> int:
    """Gives the first free block. It is in group 0, which always has a block bitmap."""
    out = debugfs(image, "ffb 1 1")
    return int(out.split(":")[-1].split()[0])


def flip_bytes(image: pathlib.Path, offset: int, count: int) -> None:
    """Changes bytes of the volume directly, so that debugfs does not calculate their checksum again."""
    with open(image, "r+b") as f:
        f.seek(offset)
        data = bytearray(f.read(count))
        f.seek(offset)
        f.write(bytes(b ^ 0x5A for b in data))


def group_desc_offset(image: pathlib.Path, group: int) -> int:
    """Gives the byte offset of a group descriptor."""
    with open(image, "rb") as f:
        f.seek(1024)
        sb = f.read(1024)
    block = 1024 << int.from_bytes(sb[24:28], "little")
    incompat = int.from_bytes(sb[96:100], "little")
    size = int.from_bytes(sb[254:256], "little") if incompat & 0x80 else 32
    first = 2048 if block == 1024 else block
    return first + group * max(size, 32)


def dir_block(image: pathlib.Path, path: str, block: int) -> int:
    """Gives the byte offset of the first block of a folder."""
    return first_block(image, path) * block


def block_bytes(image: pathlib.Path) -> int:
    """Gives the bytes of one block."""
    with open(image, "rb") as f:
        f.seek(1024 + 24)
        return 1024 << int.from_bytes(f.read(4), "little")


def patch(image: pathlib.Path, offset: int, data: bytes) -> None:
    """Writes bytes into the volume directly."""
    with open(image, "r+b") as f:
        f.seek(offset)
        f.write(data)


def name_offset(image: pathlib.Path, folder: str, name: bytes) -> int:
    """Gives the byte offset of a name in the blocks of a folder (the journal can have old copies of the blocks)."""
    size = block_bytes(image)
    data = image.read_bytes()
    for block in [w for w in debugfs(image, f'blocks "{folder}"').split() if w.isdigit()]:
        at = data.find(name, int(block) * size, (int(block) + 1) * size)
        if at >= 0:
            return at
    raise RuntimeError(f"{folder} has no name {name!r}")


def with_debugfs(*commands) -> object:
    """Gives a damage that runs debugfs commands; a command can be a function of the image."""
    def apply(image: pathlib.Path) -> None:
        debugfs(image, *[c(image) if callable(c) else c for c in commands], write=True)
    return apply


def damages(features: str) -> list:
    """Gives the kinds of damage (finding code, function that damages the image) for a volume with these features."""
    out = [
        ("link-count", with_debugfs('set_inode_field "/small.txt" links_count 1')),
        ("unattached", with_debugfs('unlink "/Folder A/Sub folder/random.bin"')),
        ("dir-entry-dangling", with_debugfs('clri "/many/file number 1 with a long name.txt"',
                                            'freei "/many/file number 1 with a long name.txt"')),
        ("bitmap-free-in-use",
         with_debugfs(lambda i: f"freeb {first_block(i, '/Folder A/Sub folder/random.bin')}")),
        ("bitmap-lost", with_debugfs(lambda i: f"setb {free_block(i)}")),
        ("unreachable", with_debugfs('unlink "/Folder A/Sub folder"')),
    ]
    out += [
        ("inode-blocks", with_debugfs('set_inode_field "/small.txt" blocks 40')),
        ("dir-size", with_debugfs('set_inode_field "/Folder A" size 99999')),
        ("cross-link", with_debugfs(lambda i: f"set_inode_field /small.txt block[{5 if 'extent' in features else 0}] "
                                              f"{first_block(i, '/Folder A/Sub folder/random.bin')}")),
        ("dir-entry-type", lambda i: patch(i, dir_block(i, "/Folder A", block_bytes(i)) + 24 + 7, b"\x07")),
        ("dot-entry", lambda i: patch(i, dir_block(i, "/Folder A/Sub folder", block_bytes(i)) + 12,
                                      (11).to_bytes(4, "little"))),
        ("name-duplicate", lambda i: patch(i, name_offset(i, "/many", b"file number 2 with a long name.txt") + 12,
                                           b"4")),
    ]
    if "resize_inode" in features:
        out.append(("resize-inode", with_debugfs("set_inode_field <7> block[DIND] 0")))
    if "extent" in features:
        out.append(("extent-header", with_debugfs('set_inode_field "/frag1.bin" block[0] 0')))
    if "metadata_csum" in features:
        out += [
            ("inode-checksum", with_debugfs('set_inode_field "/small.txt" checksum 0x1234')),
            ("super-checksum", lambda i: flip_bytes(i, 1024 + 0x3FC, 2)),
        ]
    if "metadata_csum" in features or "uninit_bg" in features or "gdt_csum" in features:
        out.append(("group-checksum", lambda i: flip_bytes(i, group_desc_offset(i, 0) + 0x1E, 2)))
    return out


def verify(tool: str, work: pathlib.Path, name: str, image: pathlib.Path) -> int:
    """Checks the clean volume, then each damaged copy. Gives the number of failures."""
    failures = 0
    report = check(tool, image)
    bad = [f for f in report["findings"] if f["level"] != "info"]
    if not report["clean"] or bad:
        failures += 1
        print(f"{name}: the volume is not clean:")
        for f in bad:
            print(f"  {f['level']} {f['code']}: {f['text']}")
    elif e2fsck_finds_errors(image):
        failures += 1
        print(f"{name}: the check gives a clean volume, but e2fsck finds errors")
    else:
        print(f"{name}: clean, {report['stats']['files']} files, {report['stats']['folders']} folders")
    features = debugfs(image, "features")
    for what, commands in damages(features):
        copy = work / f"{name}-{what}.img"
        shutil.copyfile(image, copy)
        commands(copy)
        got = check(tool, copy)
        if got["counts"].get(what, 0) == 0:
            failures += 1
            print(f"{name}: the check did not find {what}: {sorted(got['counts'])}")
        elif not e2fsck_finds_errors(copy, what):
            failures += 1
            print(f"{name}: the check found {what}, but e2fsck found no error")
        failures += verify_repair(tool, name, copy, what)
        copy.unlink()
    return failures


def verify_repair(tool: str, name: str, copy: pathlib.Path, what: str) -> int:
    """Repairs a damaged copy, then requires a clean check with no warning and a clean e2fsck. Gives 1 for a
    failure."""
    code, report = repair(tool, copy)
    after = check(tool, copy)
    bad = [f for f in after["findings"] if f["level"] != "info"]
    if code != 0 or not after["clean"] or bad:
        print(f"{name}: the repair of {what} did not make the volume clean:")
        for f in bad:
            print(f"  {f['level']} {f['code']}: {f['text']}")
        return 1
    errors = e2fsck_errors(copy)
    if errors:
        print(f"{name}: after the repair of {what}, e2fsck finds errors:\n{errors}")
        return 1
    print(f"{name}: repaired {what} with {len(report['actions'])} changes")
    return 0


def main() -> int:
    """Makes and fills each volume, checks it, then checks the damaged copies."""
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    tool = sys.argv[1]
    work = pathlib.Path(sys.argv[2]).resolve()
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    failures = 0
    for name, kind, block, extra in VOLUMES:
        image = make_volume(work, name, kind, block, extra)
        failures += verify(tool, work, name, image)
    if failures:
        print(f"{failures} failures")
        return 1
    print("All volumes agree")
    return 0


if __name__ == "__main__":
    sys.exit(main())
