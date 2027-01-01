# macrophage

A white blood cell that shrinks and converts your screenshots and pictures. It lives in the menu bar or tray of your Mac,
Windows or Ubuntu computer. Take a screenshot, or drag a picture onto the cell, and it gives back a smaller one in the
format you chose.

**Website: [macrophage.app](https://macrophage.app)**

**Written in [Blood](https://github.com/anomalyco/blood)** ([blood-lang.org](https://blood-lang.org)), version 0.0.28, with one
file per system, in Objective-C or C, for the parts Blood does not cover.

[![Listed on blood.so](https://blood.so/badges/matholamew--macrophage.svg)](https://blood.so/project/matholamew--macrophage/?utm_source=github&utm_medium=badge)

**It stays out of the way.** With nothing to do it is hidden, runs no clock and draws nothing. It comes out when:

- a new screenshot lands in the folder where your computer saves them (it finds that folder itself)
- on Windows, also when you take a screenshot that is only copied: Print Screen, Alt+Print Screen or Windows+Shift+S.
  Other pictures you copy are left alone
- you start dragging a picture in another app
- you right-click pictures in your file manager and pick "Shrink with macrophage"
- you pick "show the cell" in its menu

Drag the finished picture out as soon as it leaves the cell. It hangs there for 30 seconds, and then both leave.
Point at it and it grows, with its size before and after and five words: copy, mark up, show file, redo (with another
blood type) and undo. A click on it puts it away. The file stays in `~/Pictures/Macrophage`.

**Several at once.** Drop two or more pictures together and they go in as one stack. The newest three then hang side by
side, and a spot such as "+5" stands for the rest: click it to open their folder. Point at one of the three for its own size and
words. All of them are on the clipboard together, as files. If one can't be read, the others still come out and a line
names it.

**From the right-click menu.** Right-click one or more pictures and pick "Shrink with macrophage". They are treated like
pictures you drag in, and macrophage starts if it was not running.

Where the line is, and what it takes to see it, differs: [see below](#the-right-click-menu).

**Mark up** hides what others should not see, before you paste it. Drag over it to blur or cover it, draw an arrow, or
crop. Click a mark to take it away. "copy" (or Enter) saves the marked picture beside the first one, with "covered",
"cropped" or "marked" in its name, and copies it. "cancel" (or Escape) changes nothing.

- The blur is not made from what is under it: it is made up, in two colours from that spot, so it can't be undone from
  the file. The first result and the original still show everything; "trash uncovered" moves both to the Trash.
- "mark up" takes the first picture off the clipboard, if it is still there. A clipboard history, such as the one in
  Windows, keeps its own copy, which macrophage cannot remove.
- "undo" takes the marks back, one round at a time.

**It forgets where a photo was taken.** No result says where a picture was taken, or with which camera, also when it could
not be made smaller and only that was taken out. The date and time it was taken stay, without the time zone, so that photos
keep their order. Which way up it goes and its colours stay too. The original is not changed. In the settings, "photo
details" can also keep everything, the place included, or remove the date as well. A marked-up picture never keeps more
than the date. When everything is kept, words that a photo program put beside the Exif (XMP, IPTC) only stay in a file
that is handed back as it was.

**It opens HEIC**, the photos of an iPhone, and turns them into JPG, WebP or PNG. HEIC is already very small, so a photo at
its full size can come out larger than it was, above all as WebP or PNG. When it is half as big again or more, the card says so and lets you keep it or make a JPG. If
you do nothing, it is kept.

- A Mac can always read them, and so can Ubuntu's desktop. If yours says it can't: `sudo apt install libheif-plugin-libde265`.
- Windows needs two parts from the Microsoft Store: "HEIF Image Extensions", which is free, and "HEVC Video Extensions",
  which some computers come with and otherwise costs about a dollar. macrophage says which one is missing.

## Get it

Take the file for your computer from the [newest release](https://github.com/matholamew/macrophage/releases/latest).
macrophage is not signed with a paid Apple or Microsoft certificate, so a Mac or a Windows computer stops it the first
time. You only need to allow it once, and only do that for a copy from this repository.

### Mac

`Macrophage-mac.zip`, for a Mac with Apple silicon and macOS 15 or later.

1. Open the zip and move macrophage to your Applications folder.
2. Open it. Your Mac says that it was not opened. Choose **Done**, not "Move to Trash".
3. Open **System Settings**, then **Privacy & Security**, and scroll down to **Security**.
4. Beside the line about macrophage, choose **Open Anyway**, and enter your password. The button is only there for about
   an hour after step 2. If it is gone, open the app again.
5. If your Mac asks whether macrophage may look in the folder with your screenshots, allow it.

### Windows

`Macrophage-windows.zip`, for Windows 10 or 11.

1. Right-click the zip and choose **Extract All**. Keep the folder where it can stay, such as Documents, and keep what is
   in it together.
2. Open `Macrophage.exe`. A box says "Windows protected your PC".
3. Choose **More info**. Only then is there a second button, **Run anyway**. Choose that.

### Ubuntu

`macrophage-ubuntu.deb`, for Ubuntu 24.04 or later on an Intel or AMD computer. There is no warning to get past.

    sudo apt install ./macrophage-ubuntu.deb

Log out and back in once, and "Shrink with macrophage" is in the right-click menu of Files.

### The right-click menu

macrophage adds "Shrink with macrophage" by itself, the first time it runs. It is for pictures only.

- **Mac:** right-click a picture in Finder. The line is in the menu itself. macrophage switches its Finder extension on
  once, the first time it runs from your Applications folder. To switch it off: "catch" in macrophage's settings, or
  System Settings, General, Login Items & Extensions.
- **Windows 11:** hold **Shift** while you right-click a picture, or right-click and choose **Show more options**. Windows
  only lets signed apps into the short menu.
- **Windows 10:** right-click a picture. The line is in the menu itself.
- **Ubuntu:** right-click a picture in Files. The line is in the menu itself, once you have installed the package and logged
  in again. If you had macrophage before 0.1.9 and it updated itself, the line is under **Scripts**. Install
  the newest `macrophage-ubuntu.deb` over it once, as above, to move it. Your settings stay.

You can turn it off under "catch" in the settings. Do that before you delete macrophage on Windows,
or the line stays in the menu.

## Settings

In the menu bar or tray icon, with Control+Option+M (Ctrl+Alt+M on Windows and Linux), or by right-clicking the cell. They stay as you set them.

- **catch**: whether to catch new screenshots, whether to skip small ones, whether to come out for a drag, and whether to be in the right-click menu
- **convert**: up to four blood types, each a saved set of choices: format (same, WebP, JPG, PNG), colors, JPG quality,
  width (a percentage, a number of pixels, or Retina to normal size) and a limit for the size of the file. "bring back the first four"
  replaces your list with the one macrophage came with; it is there once yours differs
- **save**: whether each result is copied, what it says about a photo, whether a marked-up picture replaces the first result, which folder it goes in, its name, with `{name}`, `{date}` and `{time}`, and
  whether to keep the original (the usual setting) or move it to the Trash once the result is saved
- **app**: which corner, how long a result stays, opening at login, and updates

"Pause for an hour" is in the menu.

## Updates

macrophage asks GitHub for the newest version a minute after it starts and every four hours after that. A newer one is
fetched, checked and tried, and takes over while the cell is hidden. If it does not open its window within a
minute, the version before comes back. You can turn this off under "app" in the settings.

To be sure, press "check for updates" there or in the menu. When a newer version is ready, the button says "restart to
update". The settings open again afterwards and say which version you have now.

Each release has a list signed with a secret key (Ed25519), and the app contains the public one. It refuses a list with
another signature, a file that does not match the list, and anything that is not newer. Your computer's own `curl`
fetches the files, and nothing about you or your pictures is sent.

On Ubuntu the package belongs to the administrator, so newer versions go in `~/.local/share/macrophage` and the
installed program starts them. No password is needed.

A copy in a folder that you cannot write to, or a Mac app opened straight from the downloads, does not update itself.

## Build

An app built on your own computer opens without a warning.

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

Needs Windows 10 or 11 and Blood 0.0.28. Keep `Macrophage.exe` and its `fonts` folder together. Settings are in
`%APPDATA%\Macrophage`.

### Ubuntu

    ./build-linux.sh      # build/macrophage_<version>_amd64.deb, after running the tests
    sudo apt install ./build/macrophage_*_amd64.deb

Needs Ubuntu 24.04 or later on an Intel or AMD computer. `.github/workflows/build.yml` lists what the build needs.
Settings are in `~/.config/macrophage`.

GitHub builds the Windows and Ubuntu versions on every push, and uses the Windows one on a real desktop
(`tests/windows.ps1`). They are under "Artifacts" on each run's page. `tests/update.sh` lets each of them update itself
from a pretend release.

### Releasing a version

1. Once: run `tools/make-keys.sh` on a Mac, and put the public key it prints in `KEY` in `update.blood`.
2. Raise the version in `package.blood`, `update.blood` and `mac/Info.plist` (`tools/version.sh` checks that they agree)
   and push to `main`.

When every test has passed on all three systems, GitHub signs and publishes it, and installed copies fetch it within four
hours. A push that leaves the version alone releases nothing. The secrets are only readable by the `release` job, which
runs for `main` alone. On a free account GitHub can only limit them like that in a public repository, so run
`tools/make-keys.sh` again after making this one public.

## What differs between systems

- **Windows:** a program cannot see what another one is dragging until it arrives, so the cell comes out for every
  dragged file, not only for pictures.
- **Ubuntu:** Wayland does not let a program stay on top or listen for a shortcut, so macrophage runs through XWayland.
  The shortcut then only works while another XWayland program is in front. For one that always works, add a custom
  shortcut in Ubuntu's keyboard settings that runs `macrophage`: starting it a second time opens the settings.

## Files

| File | What it does |
|---|---|
| `main.blood` | the app: events, the queue, converting beside the drawing |
| `hunt.blood` | which screenshots are new and finished, how long the cell stays, the choices |
| `meal.blood` | the cell's movements, as numbers over time |
| `cell.blood` | the cell itself, a shader |
| `mark.blood` | blur, cover, arrow and crop, drawn into the picture |
| `photo.blood` | opening pictures the right way up, HEIC too, and leaving out where they were taken |
| `recipe.blood`, `quantize.blood`, `png.blood` | turning pictures into other pictures |
| `update.blood` | finding, checking and installing a newer version |
| `mac/finder.m` | the line in the right-click menu of Finder, an extension that cannot open your files |
| `linux/files_menu.c` | the line in the right-click menu of Ubuntu's Files |
| `view.blood` | labels and the options window |
| `portrait.blood` | the living cell in the settings window, worked out without the graphics card |
| `cell_mac.m`, `cell_win.c`, `cell_linux.c` | menu bar or tray, dragging, shortcut, folder watching, drawing the cell, for each system |

## Limits

It reads PNG, JPG, WebP, BMP, TIFF, TGA, QOI and HEIC, up to 64 million pixels. It cannot write HEIC or AVIF, and its WebP is always
lossless after the colours are reduced. An animated GIF comes out as one still picture.

Colour reduction is adapted from Transfuse (MIT), see `THIRD_PARTY.txt`.

## License

MIT, see `LICENSE`. The parts made by others keep their own licenses, listed in `THIRD_PARTY.txt`.

Designed and directed by [matholamew](https://github.com/matholamew). Build assisted by AI.
