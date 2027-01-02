# GlassDock

A floating, Mac-style "glass" dock and control panel for Windows 11, written in C++ with the
plain Win32 API.

## Download

Get the latest version from the [Releases page](https://github.com/hotsh0t-ux/Glass-Dock/releases/latest).

| File | Use it when |
|---|---|
| `GlassDock-<version>-setup.exe` | You want it installed: Start menu entry, optional start with Windows, uninstaller |
| `GlassDock-<version>-portable.zip` | You want to run it from any folder or a USB stick |

Neither needs administrator rights. The files are not code-signed, so Windows SmartScreen may warn
you: choose **More info > Run anyway** if you trust the download. If Smart App Control blocks it,
do not turn your protection off just for this.

**Portable:** extract the whole zip and run `GlassDock.exe`. While `portable.txt` sits beside it,
settings, pins and the log are kept in the `data` folder there. **Start with Windows** still writes
one entry to your user registry, so turn it off before you move or delete the folder.

## Features

- Floating dock with a refracting or frosted glass look and adjustable transparency
- Pinned and running apps, with magnification, drag to reorder, and import of your taskbar pins
- Khaled's Mac Animation Engine: a genie effect when a window is minimised, and when it is opened again from the dock
- App tray icons behind an up arrow
- Control panel: Wi-Fi, Bluetooth, Airplane mode, Do Not Disturb, Night Light, brightness, volume,
  battery, and what is playing with cover art
- Text and black logos turn white when what is behind the glass is dark
- Stays up or hides for maximised windows, your choice; hides for full-screen apps and games
- Adjustable dock and icon size

## Use it

| Action | Result |
|---|---|
| Click an icon | Open, switch to, or minimise the app |
| Click it again while the window is still moving | Turn it round |
| Middle-click | Open a new window |
| Click and hold an icon, then drag | Move it. Dragging an open app among the pinned ones pins it |
| Right-click an icon | Pin, unpin, close |
| Right-click the dock > Import pins | Copy the pins from the Windows taskbar (also done on first run) |
| Right-click the dock or Start | Glass style, live background, Khaled's Mac Animation Engine on or off, size, transparency, start with Windows, quit |
| Right-click the dock > Dock visibility | Keep the dock up, or hide it for maximised windows |
| Ctrl + scroll over the dock | Change the dock size |
| Toggle-switch icon | Control panel |
| Clock | Windows notifications and calendar |

In the control panel, click a tile to switch it on or off and right-click it for the matching
Windows settings page.

**Your Windows taskbar** is hidden while GlassDock runs and comes back when you choose
**Quit GlassDock**. If the dock was ended by force and the taskbar stays missing, run
`GlassDock.exe --restore`.

## Known limits

- GlassDock has been tried on very few PCs.
- Main screen only.
- Khaled's Mac Animation Engine follows the "animate windows" setting of Windows. Minimising with a keyboard shortcut
  shows the normal Windows animation, and so may a program that draws its own title bar.
- Do Not Disturb, Night Light and Airplane mode use methods Microsoft does not document, so a
  Windows update could break them.
- With **Live background** on, the dock does not appear in screenshots or screen sharing.
- A tray app that was already running may need restarting before its icon or menu works fully.
- Audio output is changed in Windows Settings; new password-protected Wi-Fi networks are handed to
  the Windows network pop-up.
- Listing Wi-Fi networks needs location access turned on in Windows.
- Bluetooth Low Energy-only devices may show just **On** instead of their name.

## If something goes wrong

Start GlassDock again and open an [issue](https://github.com/hotsh0t-ux/Glass-Dock/issues). The log is
`%APPDATA%\GlassDock\log.txt` (portable: `data\log.txt`). It lists programs and folder paths on
your PC, so read it before you share it. If a Windows feature crashed the dock, the next start
skips that feature; deleting `settings.ini` in the same folder turns it back on.

## Build it yourself

With CMake and either Visual Studio (C++ workload) or MinGW-w64:

    cmake -S . -B build
    cmake --build build --config Release

With MinGW, add `-G "MinGW Makefiles"` to the first command. Release files are built with
MinGW-w64; the Visual Studio build has not been tried.

The installer and portable zip are made on Linux with NSIS and the MinGW-w64 tools:

    installer/build-release.sh 1.1.0 build/GlassDock.exe dist

## License

GlassDock is free software under the [GNU General Public License v3.0](LICENSE). It comes with
no warranty. The genie effect is based on [Lumra](https://github.com/nylla8444/lumra) (MIT); see
[THIRD-PARTY.txt](THIRD-PARTY.txt).
