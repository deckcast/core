# Lock down a guest terminal

This guide is for a computer that guests use, for example a request terminal in a bar. The screen lock of the program keeps guests in the program. The steps below stop the keys and the system functions that a program cannot stop.

The files are in [`resources/kiosk`](../resources/kiosk).

## Before you start

1. Test all the steps on one computer.
2. Make a standard account for the guests. Do not give it administrator rights.
3. Keep an administrator account with a password that you know.
4. Set up a remote connection (Remote Desktop, Screen Sharing or SSH). It is a second way in when the screen is locked down.
5. Set a PIN in the program, on the settings page **Screen lock**.
6. Lock the USB ports, the power button and the keyboard cable in a case. A person who can start the computer from a USB drive can go around all of these settings. Set a firmware password and encrypt the disk where you can.

## What the program does

While the screen is locked, the program takes the keyboard:

| System | Keys that the program stops | Keys that need the steps below |
| --- | --- | --- |
| Windows | Windows key, Alt+Tab, Alt+Esc, Ctrl+Esc, Ctrl+Shift+Esc, Print Screen, Sleep, and the keys that start a browser, mail or other programs | Ctrl+Alt+Del, Windows+L |
| macOS | Command+Tab, Command+H, Command+Option+Esc. With the Accessibility permission, also Command+Space and the other hot keys of macOS | The power button, and the hot keys of macOS when there is no permission |
| Linux with X11 | All hot keys of the desktop and the window manager | Ctrl+Alt+F1 to F12, Ctrl+Alt+Backspace, Alt+SysRq |
| Linux with Wayland | The hot keys of the desktop, if the desktop has the protocol `keyboard-shortcuts-inhibit`. Some desktops ask the user first | Ctrl+Alt+F1 to F12, Alt+SysRq, and all hot keys if the desktop does not have the protocol |

Alt+F4 on Windows goes to the program, which asks for the PIN.

## Windows

### Choose a method

| Method | Editions | Effect |
| --- | --- | --- |
| Policies (below) | Pro, Enterprise, Education | The desktop stays, but guests cannot use its functions |
| [Assigned Access](https://learn.microsoft.com/en-us/windows/configuration/assigned-access/overview) | Pro, Enterprise, Education | Guests can start only the programs in a list |
| [Shell Launcher](https://learn.microsoft.com/en-us/windows/configuration/shell-launcher/) | Enterprise, Education, IoT Enterprise | The program replaces the desktop |
| [Keyboard Filter](https://learn.microsoft.com/en-us/windows/configuration/keyboard-filter/) | Enterprise, Education, IoT Enterprise | Windows stops the keys, also Ctrl+Alt+Del |

For the best result on Enterprise, Education or IoT Enterprise, use the policies, Shell Launcher and Keyboard Filter together. This guide is not for Windows Home, which has no Group Policy.

### Policies with the script

The script writes the registry values of the policies for one account. It keeps the old values, so that you can undo it.

1. Sign in to the guest account one time, and sign out.
2. Sign in as an administrator, and copy the folder `resources/kiosk/windows` to the computer.
3. Open PowerShell as an administrator in that folder, and run:

   ```powershell
   powershell -ExecutionPolicy Bypass -File .\Set-KioskPolicy.ps1 -User guest
   ```

4. Restart the computer.

To undo it, run the same command with `-Undo` from the administrator account.

In a domain, use the Group Policy settings from the table, because a domain policy can replace the values of the script.

### Policies for guests

The Group Policy settings are below **User Configuration > Administrative Templates**. The registry keys are below `HKEY_CURRENT_USER` of the guest account. A standard account cannot write to the `Policies` keys, so an administrator must do it.

| Group Policy setting | Registry key | Value | Data |
| --- | --- | --- | --- |
| System > Ctrl+Alt+Del Options > Remove Task Manager | `Software\Microsoft\Windows\CurrentVersion\Policies\System` | `DisableTaskMgr` | 1 |
| System > Ctrl+Alt+Del Options > Remove Lock Computer | The same key | `DisableLockWorkstation` | 1 |
| System > Ctrl+Alt+Del Options > Remove Change Password | The same key | `DisableChangePassword` | 1 |
| System > Prevent access to registry editing tools | The same key | `DisableRegistryTools` | 1 |
| System > Ctrl+Alt+Del Options > Remove Logoff | `Software\Microsoft\Windows\CurrentVersion\Policies\Explorer` | `NoLogoff` | 1 |
| Windows Components > File Explorer > Turn off Windows Key hotkeys | The same key | `NoWinKeys` | 1 |
| Start Menu and Taskbar > Remove and prevent access to the Shut Down, Restart, Sleep, and Hibernate commands | The same key | `NoClose` | 1 |
| Start Menu and Taskbar > Remove Run menu from Start Menu | The same key | `NoRun` | 1 |
| Windows Components > AutoPlay Policies > Turn off Autoplay (all drives) | The same key | `NoDriveTypeAutoRun` | 255 |
| System > Prevent access to the command prompt (batch files continue to work) | `Software\Policies\Microsoft\Windows\System` | `DisableCMD` | 2 |
| Start Menu and Taskbar > Remove Notifications and Action Center | `Software\Policies\Microsoft\Windows\Explorer` | `DisableNotificationCenter` | 1 |
| Start Menu and Taskbar > Notifications > Turn off toast notifications | `Software\Policies\Microsoft\Windows\CurrentVersion\PushNotifications` | `NoToastApplicationNotification` | 1 |

These values have no Group Policy setting. They stop the windows that open when a guest pushes Shift five times, or holds a Shift key or Num Lock:

| Registry key | Value | Data (text) |
| --- | --- | --- |
| `Control Panel\Accessibility\StickyKeys` | `Flags` | 506 |
| `Control Panel\Accessibility\Keyboard Response` | `Flags` | 122 |
| `Control Panel\Accessibility\ToggleKeys` | `Flags` | 58 |

### Policies for the computer

These settings are below **Computer Configuration**, and the registry keys are below `HKEY_LOCAL_MACHINE`. They are for all accounts.

| Group Policy setting | Registry key | Value | Data |
| --- | --- | --- | --- |
| Administrative Templates > System > Logon > Hide entry points for Fast User Switching | `Software\Microsoft\Windows\CurrentVersion\Policies\System` | `HideFastUserSwitching` | 1 |
| Windows Settings > Security Settings > Local Policies > Security Options > Shutdown: Allow system to be shut down without having to log on (Disabled) | The same key | `ShutdownWithoutLogon` | 0 |
| Administrative Templates > Windows Components > Edge UI > Allow edge swipe (Disabled) | `Software\Policies\Microsoft\Windows\EdgeUI` | `AllowEdgeSwipe` | 0 |

After these policies, Ctrl+Alt+Del still opens a blue screen, but the screen has almost no functions. Only Keyboard Filter stops the key itself.

### Keyboard Filter

Do these steps in PowerShell as an administrator:

1. Turn on the function, and restart the computer:

   ```powershell
   Dism /Online /Enable-Feature /FeatureName:Client-KeyboardFilter
   ```

2. Stop the keys:

   ```powershell
   $keys = 'Ctrl+Alt+Del', 'Win+L', 'Shift+Ctrl+Esc', 'Ctrl+Esc', 'Alt+Tab', 'Windows'
   Get-WmiObject -Namespace root\standardcimv2\embedded -Class WEKF_PredefinedKey |
       Where-Object { $keys -contains $_.Id } |
       ForEach-Object { $_.Enabled = $true; $_.Put() | Out-Null }
   ```

The filter does not stop the keys of administrators. When a person pushes the left Windows key five times, the Welcome screen opens. This is the way out for you, and guests can find it too. To use a different key, change `BreakoutKeyScanCode` of the class `WEKF_Settings`. The filter does not work in Safe Mode or in a Remote Desktop session.

### Shell Launcher

1. Turn on the function:

   ```powershell
   Dism /Online /Enable-Feature /All /FeatureName:Client-EmbeddedShellLauncher
   ```

2. Set the program as the shell of the guest account. The number 0 starts the program again when it stops:

   ```powershell
   $sid = (Get-LocalUser guest).SID.Value
   $shell = [wmiclass]'\\localhost\root\standardcimv2\embedded:WESL_UserSetting'
   $shell.SetDefaultShell('explorer.exe', 0)
   $shell.SetCustomShell($sid, 'C:\Program Files\DeckCast\Air\deckcast-air.exe', $null, $null, 0)
   $shell.SetEnabled($true)
   ```

To undo it, run `$shell.SetEnabled($false)`.

### Start and updates

- To sign in the guest account at the start, use [Autologon](https://learn.microsoft.com/en-us/sysinternals/downloads/autologon) from Microsoft. It encrypts the password. The registry value `DefaultPassword` does not.
- To start the program, put a shortcut in the folder `shell:startup` of the guest account. Shell Launcher does not need this.
- Set the active hours of Windows Update, so that the computer does not restart during opening hours.

### Leave the terminal

1. Unlock the program with the PIN, and close it.
2. Restart the computer with a remote connection, or with the power button.
3. Hold Shift while Windows starts to stop the automatic sign-in, and sign in as the administrator.

Do a test of this procedure before you open the terminal for guests.

## macOS

1. Install `resources/kiosk/macos/deckcast-kiosk.mobileconfig`: open the file, then install it in **System Settings > General > Device Management**. In a company, send it with the device management server.
2. Permit the program in **System Settings > Privacy & Security > Accessibility**. Without this permission, Command+Space and the other hot keys of macOS still work.
3. Set all corners to **-** in **System Settings > Desktop & Dock > Hot Corners**, in the guest account.
4. Add the program to **System Settings > General > Login Items**, in the guest account.
5. To sign in at the start, set **Automatically log in as** in **System Settings > Users & Groups**. This function is not available when FileVault is on.

The profile is for all accounts of the Mac:

| Payload | Key | Effect |
| --- | --- | --- |
| `com.apple.loginwindow` | `LogOutDisabledWhileLoggedIn`, `RestartDisabledWhileLoggedIn`, `ShutDownDisabledWhileLoggedIn`, `PowerOffDisabledWhileLoggedIn` | The Apple menu does not log out, restart or shut down |
| `com.apple.loginwindow` | `DisableScreenLockImmediate` | Guests cannot lock the Mac |
| `com.apple.loginwindow` | `DisableConsoleAccess` | The login name `>console` does not open the command line |
| `com.apple.applicationaccess` | `allowAirDrop`, `allowAssistant`, `allowDictation`, `allowScreenShot` | No AirDrop, Siri, dictation or screenshots |

To undo it, remove the profile in **Device Management**. macOS asks for an administrator.

With a device management server, you can also send the payload `com.apple.asam` with the bundle identifier and the team identifier of the program. It gives the program the Accessibility permission. macOS refuses this payload when you install it by hand.

## Linux and BSD

### Cage: one program and no desktop

This is the best method for a terminal. [Cage](https://github.com/cage-kiosk/cage) is a Wayland compositor that shows one program. It has no hot keys, no panel and no second window, and Ctrl+Alt+F1 to F12 do not work.

1. Install `cage`, and set up SSH.
2. Make the account: `sudo useradd --create-home kiosk`
3. Copy the files, from the folder `resources/kiosk/linux`:

   ```sh
   sudo cp etc/default/deckcast-kiosk /etc/default/
   sudo cp etc/pam.d/deckcast-kiosk /etc/pam.d/
   sudo cp etc/systemd/system/deckcast-kiosk@.service /etc/systemd/system/
   sudo cp etc/sysctl.d/90-deckcast-kiosk.conf /etc/sysctl.d/
   ```

4. Set `PROGRAM` in `/etc/default/deckcast-kiosk` to the path of the program.
5. Disable the display manager of the desktop, for example `sudo systemctl disable gdm`.
6. Start the terminal at each start of the computer:

   ```sh
   sudo systemctl daemon-reload
   sudo systemctl enable deckcast-kiosk@tty1.service
   sudo systemctl set-default graphical.target
   sudo reboot
   ```

systemd starts the program again when it stops. To undo it, disable the unit through SSH and enable the display manager.

### GNOME

Use this method when the computer must keep its desktop. The settings are for all users of the computer.

1. Copy `etc/dconf/db/local.d/90-deckcast-kiosk` and `etc/dconf/db/local.d/locks/90-deckcast-kiosk` to the same places below `/etc`.
2. Make sure that `/etc/dconf/profile/user` has these lines:

   ```text
   user-db:user
   system-db:local
   ```

3. Run `sudo dconf update`, and sign in again.

To undo it, delete the two files and run `sudo dconf update`.

### Consoles and power keys

| File | Effect | Applicable to |
| --- | --- | --- |
| `etc/X11/xorg.conf.d/90-deckcast-kiosk.conf` | Stops Ctrl+Alt+F1 to F12 and Ctrl+Alt+Backspace | X11, on Linux and the BSDs |
| `etc/systemd/logind.conf.d/90-deckcast-kiosk.conf` | Gives no login on the text consoles, and ignores the power keys and the lid | systemd |
| `etc/sysctl.d/90-deckcast-kiosk.conf` | Stops Alt+SysRq | Linux |

Copy each file that you need to the same place below `/etc`, and restart the computer. Without text consoles, SSH is the only way in when the program does not start.

## Check the terminal

Lock the screen, and try each of these as a guest. Write down each one that leaves the program:

1. The Windows key or Command+Space, Alt+Tab or Command+Tab, and Alt+F4 or Command+Q.
2. Ctrl+Alt+Del, Ctrl+Shift+Esc and Windows+L.
3. Ctrl+Alt+F3 and Ctrl+Alt+Backspace.
4. Shift five times.
5. A swipe from each edge of a touch screen, and each corner with the mouse.
6. A USB drive and a second keyboard.
7. A short push of the power button.
8. A restart of the computer. The program must start with the screen locked.
