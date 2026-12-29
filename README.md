# GlassDock

A floating, Mac-style glass dock and control panel for Windows 11, written in C++.

This is a first version. It was built and smoke-tested on Linux with Wine, **not on real Windows**,
so expect some things to need fixing.

## Run it
1. Build it (see **Build it yourself** below). The repository holds source code only.
2. Put `GlassDock.exe` in a folder you will keep and double-click it. No installer and no admin rights are needed.
3. The program is not code-signed, so Windows may warn you. Choose **More info > Run anyway**.
   If Smart App Control blocks it, do not turn off your protection just for this; tell me instead.

## If it closes or disappears
Start it again, then send me `%APPDATA%\GlassDock\log.txt` (paste that path into File Explorer's
address bar). If a Windows feature crashed it, the next start skips that feature. Deleting
`settings.ini` in the same folder turns skipped features back on.

## Use it
| Action | Result |
|---|---|
| Click an icon | Open, switch to, or minimise the app |
| Middle-click | Open a new window |
| Right-click an icon | Pin, unpin, close |
| Right-click the dock or Start | Glass style, taskbar options, start with Windows, quit |
| Wi-Fi / sound / battery button | Control panel |
| Clock | Windows notifications and calendar |

## Your Windows taskbar
It is hidden while GlassDock runs, and comes back when you choose **Quit GlassDock**. If it was
ended by force and the taskbar stays missing, run `GlassDock.exe --restore`.

## Control panel
Click a tile to switch it on or off. Right-click it for the Windows settings page.
Do Not Disturb, Night Light and Airplane mode use methods Microsoft does not document, so a
Windows update could break them; the dock then opens Settings instead.

## Full screen
The dock hides for full-screen apps. Push the pointer to the bottom edge to bring it up.
It stays hidden in games. Games are recognised by several clues, so tell me if one is missed.

## Size and tray icons
Hold Ctrl and scroll over the dock, or right-click it and choose **Dock size**.
App tray icons are behind the up arrow in the dock. Click and right-click them as usual. An app that was already
running may need restarting before its icon shows. Windows' own Wi-Fi, volume and battery icons
are covered by the control panel instead.

## Known limits
- Main screen only.
- Audio output is changed in Windows Settings.
- A tray app that was already running may only open on click, without its menu, until it is restarted.
- A new Wi-Fi network (with a password) is handed to the Windows network pop-up.
- Listing Wi-Fi networks needs location access turned on in Windows.
- With live glass on, the dock does not appear in screenshots or screen sharing.

## Build it yourself
With CMake and either Visual Studio (C++ workload) or MinGW-w64:

    cmake -S . -B build
    cmake --build build --config Release

The exe has so far been built only with MinGW-w64. The Visual Studio build has not been tried.
With MinGW, add `-G "MinGW Makefiles"` to the first command.
