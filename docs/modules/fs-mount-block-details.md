# Mount block: details

This file gives the details of [fs-mount-block.md](fs-mount-block.md).

## Design

`MountBlock` is the public interface. Each system has one subclass:

| Class | File | Method |
| --- | --- | --- |
| `WindowsBlock` | `src/mount_block.cpp` | diskpart and reg. |
| `UdevBlock` | `src/mount_block.cpp` | sh and udevadm, through pkexec when the process is not root. |
| `DiskArbitrationBlock` | `src/platform/macos/mount_block_macos.cpp` | A Disk Arbitration session on its own dispatch queue. |

`WindowsBlock` and `UdevBlock` share the base class `CommandBlock`. It keeps the restore data and calls `undo()` one time from `stop()`. They run programs through a `dc::ProcessRunner` (`deckcast/base/process.hpp`). Thus the code is portable and the tests run it on all systems with a fake runner. The platform files (`src/platform/*/mount_block_*.cpp`) choose the method and the paths of the programs. `src/mount_block_internal.hpp` declares the shared code for the platform files and the tests.

## Windows

`start_mount_block()` runs these steps. It uses `diskpart.exe` and `reg.exe` from the system folder.

1. diskpart `san` and `automount`: read the SAN policy and the automount state.
2. `reg query HKLM\SYSTEM\CurrentControlSet\Control\StorageDevicePolicies /v WriteProtect`: read the write protection. Exit code 1 means no value.
3. diskpart `san policy=OfflineAll` and `automount disable`.
4. `reg add ... /v WriteProtect /t REG_DWORD /d 1 /f`. If this step fails, step 3 is undone.

The restore data is one line, for example `diskpart san=OnlineAll automount=1 write_protect=-`. A `-` means that the value did not exist, and `stop()` deletes it.

Effects:

- `OfflineAll` keeps a new disk offline: Windows gives no drive letter and does not mount its volumes. Dub can read the disk as `\\.\PhysicalDriveN`.
- Windows records the offline state for each disk. After forensic mode stops, a disk that was connected during the block can stay offline. Use Disk Management or diskpart `online disk` to put it online.
- `WriteProtect` makes the volumes of USB storage read-only when Windows mounts them, for example a flash drive that Windows calls removable.
- diskpart needs administrator rights. Without them, `run_process()` fails with `unsupported`, and `start_mount_block()` changes nothing.
- The parser reads the English output of diskpart. On Windows in another language, the start can fail with `parse`. Nothing is changed in this case.

## Linux

The rule file is `/run/udev/rules.d/99-deckcast-forensic.rules`:

```
SUBSYSTEM=="block", ENV{ID_BUS}=="usb", ENV{UDISKS_IGNORE}="1", ENV{UDISKS_AUTO}="0"
SUBSYSTEM=="block", KERNEL=="mmcblk*", ENV{UDISKS_IGNORE}="1", ENV{UDISKS_AUTO}="0"
```

One `sh -c` command writes the file and runs `udevadm control --reload`, so pkexec asks for the password one time. If a command fails, sh removes the file again. pkexec exit codes 126 and 127 (no password, or no permission) give `unsupported`. `/run` is a tmpfs, so a restart removes the rule. The restore data is `udev FOLDER`.

udisks2 and the desktop (GNOME, KDE) do not mount or show a device with `UDISKS_IGNORE=1`. A mount that a person types (`mount /dev/sdb1 ...`) or an `/etc/fstab` line still works.

## macOS

`DARegisterDiskMountApprovalCallback()` adds a callback for all disks. The callback refuses (`kDAReturnNotPermitted`) a disk with `kDADiskDescriptionDeviceInternalKey` false. Internal disks and disks with no value (for example disk images) are accepted. The block needs no rights. The block lives only while the process runs, so the restore data is empty.

## Tests

`tests/mount_block_test.cpp`:

- The parsers of the diskpart output, the reg output and the restore data.
- The order of the commands when the Windows block starts and stops, with a fake runner.
- The undo of the diskpart settings when `reg add` fails.
- A start without administrator rights changes nothing.
- The udev commands with pkexec, and the pkexec exit code 126.
- `restore_from_data()` for empty, Windows, udev and unknown data.
- On Linux and macOS, a real shell writes and removes the rule file in a temporary folder (udevadm is replaced with `true`). With `false`, the start fails and the file is removed.

The macOS callback and the real system changes are not tested in CI, because they change the settings of the runner.

## Benchmarks

The block runs one time when forensic mode starts or stops. It is not hot-path code, so it has no benchmark.
