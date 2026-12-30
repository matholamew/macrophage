# Macrophage

A white blood cell that lives in your Mac's menu bar and eats pictures. Take a screenshot, or drag a
picture onto the cell, and it gives back a smaller one in the format you chose.

**Written in [Blood](https://github.com/anomalyco/blood)** ([blood-lang.org](https://blood-lang.org)), version 0.0.28, with one
Objective-C file for the parts Blood does not cover.

**Today it only works on a Mac.** Windows and Linux are planned. On Linux it builds and its tests run, but with a
stand-in (`cell_stub.c`) that draws no cell and catches no drags.

**It stays out of the way.** With nothing to do it is hidden, runs no clock and draws nothing. It comes out when:

- a new screenshot lands in the folder where your Mac saves them (it finds that folder itself)
- you start dragging a picture in another app
- you pick "show the cell" in its menu

The finished picture hangs beside the cell for 30 seconds, ready to be dragged somewhere, and then both leave.
Point at it and it grows, with its size before and after and four buttons: copy, show in Finder, redo with
another blood type, undo. A click on it puts it away. The file stays in `~/Pictures/Macrophage`.

## Settings

In the menu bar icon, with Control+Option+M, or by right-clicking the cell. They stay as you set them.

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

Needs a Mac with Apple silicon, macOS 15 or later, and Apple's command line tools. The first run downloads the Blood compiler
into `~/Library/Caches/macrophage-build` (about 500 MB, safe to delete); nothing else on the Mac changes.

    ./build.sh            # build/Macrophage.app, after running the tests
    ./build.sh install    # also copies it to ~/Applications

The app is not signed with an Apple developer account, so macOS asks again for access to the Desktop
folder after each new build. To remove it: quit it, delete the app, `~/Library/Application Support/Macrophage`
and, if you do not want the results, `~/Pictures/Macrophage`.

## Files

| File | What it does |
|---|---|
| `main.blood` | the app: events, the queue, converting beside the drawing |
| `hunt.blood` | which screenshots are new and finished, how long the cell stays, the choices |
| `meal.blood` | the cell's movements, as numbers over time |
| `cell.blood` | the cell itself, a shader |
| `recipe.blood`, `quantize.blood`, `png.blood` | turning pictures into other pictures |
| `view.blood` | labels and the options window |
| `cell_mac.m` | menu bar, dragging, shortcut, folder watching, drawing into Blood's window |
| `cell_stub.c` | stands in for that on Linux, for tests |

## Limits

It reads PNG, JPG, WebP, BMP, TIFF, TGA and QOI. It cannot read HEIC or write AVIF, and its WebP is always
lossless after the colours are reduced. An animated GIF comes out as one still picture.

Colour reduction is adapted from Transfuse (MIT), see `THIRD_PARTY.txt`.

## License

MIT, see `LICENSE`. The parts made by others keep their own licenses, listed in `THIRD_PARTY.txt`.
