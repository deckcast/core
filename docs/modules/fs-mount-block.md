# Mount block

`deckcast/fs/mount_block.hpp` stops the system from mounting USB drives and memory cards that are connected while the block is active. Use it for forensic work, so that the system does not write to the evidence drive (for example the last mount time, the journal or the "dirty" flag). The overview of the module is in [fs.md](fs.md). The design, the system settings and the tests are in [fs-mount-block-details.md](fs-mount-block-details.md).

| System | Method | Rights | After a crash |
| --- | --- | --- | --- |
| Windows | The SAN policy `OfflineAll`, no automatic mounting of new volumes (diskpart), and the USB write protection (`StorageDevicePolicies\WriteProtect` = 1). | Administrator | The settings stay. Call `restore_mount_block()` with the saved restore data. |
| Linux | A udev rule in `/run/udev/rules.d` that tells udisks to ignore USB drives and memory cards. | Root (pkexec asks for the password) | The rule stays until the computer restarts. Call `restore_mount_block()`. |
| macOS | A Disk Arbitration approval callback that refuses the mount of external disks. | None | The system removes the callback when the process ends. |

## Use

1. Call `can_block_mounts()`.
2. Call `start_mount_block()`. Keep the `MountBlock`.
3. Save `restore_data()` in the settings of the application.
4. Connect the drive. The system does not mount it. Open the drive with `open_removable_drive(device, DriveAccess::read_only)`.
5. Call `stop()`, then remove the saved restore data.
6. At the next start, if the settings have restore data, call `restore_mount_block()` with it.

The block does not unmount a volume that is already mounted. Remove the drive before you start the block.

A mount block is not a hardware write blocker. Use a hardware write blocker when the law or your procedure tells you to.
