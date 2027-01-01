**Which file?** Mac: `Macrophage-mac.zip`. Windows: `Macrophage-windows.zip`. Ubuntu: `macrophage-ubuntu.deb`. Leave the others: macrophage uses them to update itself.

**The first time you open it, your computer stops it**, because it is not signed with a paid certificate. You only need to allow it once.

**Mac** (`Macrophage-mac.zip`, Apple silicon, macOS 15 or later)
1. Move macrophage to Applications and open it. Choose **Done**, not "Move to Trash".
2. Open **System Settings**, **Privacy & Security**, scroll down to **Security** and choose **Open Anyway**.

**Windows** (`Macrophage-windows.zip`, Windows 10 or 11)
1. Right-click the zip and choose **Extract All**, then open `Macrophage.exe`.
2. In the box "Windows protected your PC", choose **More info**, then **Run anyway**.

**Ubuntu** (`macrophage-ubuntu.deb`, 24.04 or later, Intel or AMD): `sudo apt install ./macrophage-ubuntu.deb`. Then log out and back in once, for the right-click menu.

**Shrink pictures from the right-click menu.** Right-click one or more pictures and pick "Shrink with macrophage":
- **Mac:** in Finder, under **Services**.
- **Windows 11:** hold **Shift** while you right-click, or choose **Show more options**. **Windows 10:** in the menu itself.
- **Ubuntu:** in the menu of Files. If it is under **Scripts**, your copy updated itself from before 0.1.9: install `macrophage-ubuntu.deb` over it once and log in again. Your settings stay.
