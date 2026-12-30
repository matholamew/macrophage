# Macrophage

A white blood cell that lives in the menu bar or tray of your Mac, Windows or Ubuntu computer and eats pictures. Take a screenshot, or drag a
picture onto the cell, and it gives back a smaller one in the format you chose.

**Written in [Blood](https://github.com/anomalyco/blood)** ([blood-lang.org](https://blood-lang.org)), version 0.0.28, with one
file per system, in Objective-C or C, for the parts Blood does not cover.

**It stays out of the way.** With nothing to do it is hidden, runs no clock and draws nothing. It comes out when:

- a new screenshot lands in the folder where your computer saves them (it finds that folder itself)
- you start dragging a picture in another app
- you pick "show the cell" in its menu

The finished picture hangs beside the cell for 30 seconds, ready to be dragged somewhere, and then both leave.
Point at it and it grows, with its size before and after and four buttons: copy, show in the file manager, redo with
another blood type, undo. A click on it puts it away. The file stays in `~/Pictures/Macrophage`.

## Settings

In the menu bar or tray icon, with Control+Option+M (Ctrl+Alt+M on Windows and Linux), or by right-clicking the cell. They stay as you set them.

- Up to four blood types, each a saved set of choices: format (same, WebP, JPG, PNG), colors, JPG quality, width (a percentage, a number of
  pixels, or Retina to normal size) and a limit for the size of the file
- Whether to catch new screenshots, whether to skip small ones, and whether to keep the original (the usual
  setting) or move it to the Trash once the result is saved
- Whether each result is copied, which folder it goes in, and its name, with `{name}`, `{date}` and `{time}`
- Which corner, how long a result stays, whether to come out for a drag, and opening at login

"Pause for an hour" is in the menu.

## Open it the first time

Macrophage is not signed with an Apple developer account, so your Mac blocks a downloaded copy at first. To allow it:

1. Move Macrophage to your Applications folder and open it. Your Mac says it can't check it. Close that message, and
   don't choose to move the app to the Trash.
2. Within an hour, open System Settings, then Privacy & Security, scroll down to Security and choose Open Anyway.
3. Enter your password.

Only do this for a copy from this repository. If you would rather not, build it yourself, as below: an app built
on your own Mac opens without this.

## Build

### Mac

Needs a Mac with Apple silicon, macOS 15 or later, and Apple's command line tools. The first run downloads the Blood compiler
into `~/Library/Caches/macrophage-build` (about 500 MB, safe to delete); nothing else on the Mac changes.

    ./build.sh            # build/Macrophage.app, after running the tests
    ./build.sh install    # also copies it to ~/Applications

The app is not signed with an Apple developer account, so macOS asks again for access to the Desktop
folder after each new build. To remove it: quit it, delete the app, `~/Library/Application Support/Macrophage`
and, if you do not want the results, `~/Pictures/Macrophage`.

### Windows

    .\build-windows.ps1   # build\Macrophage\, after running the tests

Needs Windows 10 or 11 and Blood 0.0.28. Keep `Macrophage.exe` and its `fonts` folder together. The program is not
signed, so Windows warns the first time: "More info", then "Run anyway". Settings are in `%APPDATA%\Macrophage`.

### Ubuntu

    ./build-linux.sh      # build/macrophage_<version>_amd64.deb, after running the tests
    sudo apt install ./build/macrophage_*_amd64.deb

Needs Ubuntu 24.04 or later on an Intel or AMD computer. `.github/workflows/build.yml` lists what the build needs.
Settings are in `~/.config/macrophage`.

GitHub builds the Windows and Ubuntu versions on every push, and uses the Windows one on a real desktop
(`tests/windows.ps1`). They are under "Artifacts" on each run's page.

## What differs between systems

- **Windows:** a program cannot see what another one is dragging until it arrives, so the cell comes out for every
  dragged file, not only for pictures.
- **Ubuntu:** Wayland does not let a program stay on top or listen for a shortcut, so Macrophage runs through XWayland.
  The shortcut then only works while another XWayland program is in front. For one that always works, add a custom
  shortcut in Ubuntu's keyboard settings that runs `macrophage`: starting it a second time opens the settings.

## Files

| File | What it does |
|---|---|
| `main.blood` | the app: events, the queue, converting beside the drawing |
| `hunt.blood` | which screenshots are new and finished, how long the cell stays, the choices |
| `meal.blood` | the cell's movements, as numbers over time |
| `cell.blood` | the cell itself, a shader |
| `recipe.blood`, `quantize.blood`, `png.blood` | turning pictures into other pictures |
| `view.blood` | labels and the options window |
| `cell_mac.m`, `cell_win.c`, `cell_linux.c` | menu bar or tray, dragging, shortcut, folder watching, drawing the cell, for each system |

## Limits

It reads PNG, JPG, WebP, BMP, TIFF, TGA and QOI. It cannot read HEIC or write AVIF, and its WebP is always
lossless after the colours are reduced. An animated GIF comes out as one still picture.

Colour reduction is adapted from Transfuse (MIT), see `THIRD_PARTY.txt`.

## License

MIT, see `LICENSE`. The parts made by others keep their own licenses, listed in `THIRD_PARTY.txt`.
