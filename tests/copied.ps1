# Presses the screenshot keys that only copy, and copies pictures that are no screenshots. Like
# windows.ps1 it needs a desktop of its own.
$ErrorActionPreference = "Stop"
Set-Location (Split-Path $PSScriptRoot)
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class Keys2 {
  [DllImport("user32")] public static extern void keybd_event(byte k, byte s, uint f, IntPtr e);
  [DllImport("user32")] public static extern void mouse_event(uint f, int x, int y, uint d, IntPtr e);
  [DllImport("user32")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32")] public static extern bool SetProcessDPIAware();
  [DllImport("user32")] static extern bool OpenClipboard(IntPtr w);
  [DllImport("user32")] static extern bool EmptyClipboard();
  [DllImport("user32")] static extern bool CloseClipboard();
  [DllImport("user32")] static extern IntPtr SetClipboardData(uint f, IntPtr h);
  [DllImport("user32")] static extern IntPtr GetForegroundWindow();
  public struct R { public int L, T, X, B; }
  [DllImport("user32")] static extern bool GetWindowRect(IntPtr w, out R r);
  [DllImport("user32", CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr w, System.Text.StringBuilder s, int n);
  public static string Front() { R r; var w = GetForegroundWindow(); GetWindowRect(w, out r); var s = new System.Text.StringBuilder(200); GetClassName(w, s, 200); return s + " " + (r.X - r.L) + "x" + (r.B - r.T); }
  // A picture without an owner, as the keys leave it.
  public static bool Ownerless(IntPtr b) { if (!OpenClipboard(IntPtr.Zero)) return false; EmptyClipboard(); bool ok = SetClipboardData(2, b) != IntPtr.Zero; CloseClipboard(); return ok; }
}
"@
[Keys2]::SetProcessDPIAware() | Out-Null
$script:bad = 0
function Check($what, $ok, $more = "") { if ($ok) { "ok    $what  $more" } else { "FAIL  $what  $more"; $script:bad++ } }
function Press($keys) { foreach ($k in $keys) { [Keys2]::keybd_event($k, 0, 1, [IntPtr]::Zero) }; Start-Sleep -Milliseconds 60; [array]::Reverse($keys); foreach ($k in $keys) { [Keys2]::keybd_event($k, 0, 3, [IntPtr]::Zero) } }
function Drag($more = 0) { [Keys2]::SetCursorPos(200, 200) | Out-Null; Start-Sleep -Milliseconds 200; [Keys2]::mouse_event(2, 0, 0, 0, [IntPtr]::Zero); foreach ($i in 1..10) { [Keys2]::SetCursorPos(200 + (30 + $more / 10) * $i, 200 + 20 * $i) | Out-Null; Start-Sleep -Milliseconds 30 }; [Keys2]::mouse_event(4, 0, 0, 0, [IntPtr]::Zero) }
function Bitmap($w, $h) { $b = New-Object Drawing.Bitmap $w, $h; $g = [Drawing.Graphics]::FromImage($b); $g.Clear([Drawing.Color]::Teal); $g.Dispose(); $b }

$data = Join-Path $env:TEMP "macrophage-copied"; $results = Join-Path $data "results"
$shots = Join-Path ([Environment]::GetFolderPath("MyPictures")) "Screenshots"
New-Item -ItemType Directory -Force $data, $shots | Out-Null
$exe = Join-Path (Get-Location) "build\Macrophage\Macrophage.exe"
function Results { @(Get-ChildItem $results -ErrorAction SilentlyContinue) }
function Start-App($auto) {
    [IO.File]::WriteAllText((Join-Path $data "choices.txt"), "auto $auto`ndrag 1`ntrash 0`nbeside 0`ncorner 1`nlinger 5`ncopy 1`nskip 0`nupdate 0`n")
    $script:app = Start-Process $exe "--data `"$data`"" -PassThru; $null = $app.Handle; Start-Sleep 6
    Check "it runs, catching $auto" (-not $app.HasExited)
}
# Does it, and gives how many new results there are once nothing more can come.
function Count($do, $wait = 9) { $n = (Results).Count; & $do | Out-Null; Start-Sleep $wait; (Results).Count - $n }
# Plain Print Screen may open the snipping screen instead. That is Windows+Shift+S again, so not here.
Set-ItemProperty "HKCU:\Control Panel\Keyboard" PrintScreenKeyForSnippingEnabled 0 -Type DWord

Start-App 1
$n = Count { Press @(0x5B, 0x2C) }; Check "Windows+Print Screen, which copies and saves, is eaten once" ($n -eq 1) $n
$n = Count { Press @(0x2C) }; Check "Print Screen is eaten once" ($n -eq 1) $n
$n = Count { Press @(0x12, 0x2C); Start-Sleep -Milliseconds 100; $script:size = [Windows.Forms.Clipboard]::GetImage().Size; $script:front = [Keys2]::Front() }; "      picture $size, window in front $front"
 Check "Alt+Print Screen is eaten once" ($n -eq 1) $n
$n = Count { Press @(0x5B, 0x10, 0x53); Start-Sleep 3; Drag }; Check "Windows+Shift+S is eaten once" ($n -eq 1) $n
$n = Count { Press @(0x5B, 0x10, 0x53); Start-Sleep 3; Drag 90 }; Check "and so is the next one" ($n -eq 1) $n
$last = Results | Sort-Object LastWriteTime | Select-Object -Last 1; "      $($last.Name) $($last.Length)"
$c = [Windows.Forms.Clipboard]::GetDataObject(); Check "the result takes its place on the clipboard" ($c.GetDataPresent("FileDrop")) ($c.GetFormats($false) -join ", ")
foreach ($late in 300, 5000) {   # another program saves what was copied, as OneDrive does
    $n = Count { Press @(0x2C); Start-Sleep -Milliseconds 200; $p = [Windows.Forms.Clipboard]::GetImage(); Start-Sleep -Milliseconds $late; $p.Save((Join-Path $shots "Saved after $late.png")) }
    Check "a copied one that is saved $late ms later is eaten once" ($n -eq 1) $n
}
$n = Count {
    [Windows.Forms.Clipboard]::SetImage((Bitmap 300 200)); Start-Sleep 1
    [Windows.Forms.Clipboard]::SetImage((Bitmap 1024 768)); Start-Sleep 1
    [Windows.Forms.Clipboard]::SetText("a password"); Start-Sleep 1
    $script:put = [Keys2]::Ownerless((Bitmap 300 200).GetHbitmap()); Start-Sleep 1
    Start-Process powershell '-STA -c "Add-Type -A System.Windows.Forms,System.Drawing; [Windows.Forms.Clipboard]::SetImage((New-Object Drawing.Bitmap 1024,768))"' -WindowStyle Hidden -Wait
}
Check "pictures copied in other programs are left alone" ($n -eq 0 -and $put) $n
Stop-Process $app; $app.WaitForExit()
Start-App 0
$n = Count { Press @(0x2C) } 6; Check "with catching switched off nothing is eaten" ($n -eq 0) $n
Stop-Process $app
"      " + ((Results | ForEach-Object Name) -join ", ")
if ($bad) { "$bad failed"; exit 1 }
