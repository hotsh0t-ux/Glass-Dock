# Changelog

All notable changes to GlassDock, newest first.

## 1.1.1 (2027-01-03)

### Added
- The genie effect is now called **Khaled's Mac Animation Engine** and can be switched off from the dock's right-click menu. It is on by default.

## 1.1.0 (2027-01-01)

### Added
- Icons slide into place while you drag to reorder, and the dragged icon glides to the pointer.
- Genie effect when an app is minimised with its own button or its dock icon, and when it is opened
  again from the dock. Click the icon again on the way to turn it round. It follows the "animate windows" setting of Windows. (Based on
  [Lumra](https://github.com/nylla8444/lumra), MIT; see THIRD-PARTY.txt.)

### Changed
- New solid, rounded icons in the control panel and on its dock button. Airplane mode and Night Light
  turn orange and Do Not Disturb indigo when on, the speaker shows the volume, networks show their
  signal, the play button turns into pause, and the battery shows a bolt while charging.
- Dock animations follow the refresh rate of the screen instead of a fixed 64 frames a second.
- Less processor work: the glass is drawn faster, reordering no longer goes through all open windows
  or writes to disk at every step, and nothing is redrawn while the dock is hidden.

### Fixed
- A maximised window could come back at its normal size when restored from the dock.
## 1.0.1 (2026-12-30)

### Fixed
- **Wi-Fi status:** Wi-Fi no longer shows "Off" while it is on when the Bluetooth feature is being
  skipped after a crash. In that case its switch now opens Windows Settings instead of doing nothing.
- **Start with Windows:** ticking this in the installer now also works if GlassDock had been
  disabled in Task Manager before.
- **Disk writes:** the dock no longer keeps rewriting `settings.ini` while it is idle.

### Changed
- GlassDock is now licensed under the GNU General Public License v3.0.

### Updating
- If you turned GlassDock off in Task Manager on purpose, untick **Start with Windows** in the
  installer, or it will be turned back on.

## 1.0.0 (2026-12-30)

### Fixed
- **Always stay up** now keeps maximised windows above the dock.
- **Start with Windows** is ticked in the menu only when Windows will really start this copy, and
  ticking it turns GlassDock back on if it was disabled in Task Manager.

## 0.9.9 (2026-12-29)

### Added
- **Dock visibility** setting: always stay up, or hide for maximised windows.

## 0.9.8 (2026-12-29)

### Added
- Installer that needs no administrator rights, and a portable version
- Drag to reorder icons
- Import of the pins from the Windows taskbar
- What is playing and connected Bluetooth device names in the control panel
- Adjustable glass transparency and icon size, and custom values for the dock size
- Text and black logos that turn white when what is behind the glass is dark
- App icon and version information

## 0.9 (2026-12-29)

- First version: floating glass dock and control panel for Windows 11
