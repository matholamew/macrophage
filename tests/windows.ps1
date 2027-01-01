# Uses the built program the way a person would, on a real desktop, and checks what comes of it.
# It moves the mouse and empties the clipboard, so it is meant for a build machine.
$ErrorActionPreference = "Stop"
Set-Location (Split-Path $PSScriptRoot)
Add-Type -AssemblyName System.Windows.Forms, System.Drawing, UIAutomationClient, UIAutomationTypes
Add-Type -ReferencedAssemblies System.Windows.Forms, System.Drawing @"
using System; using System.Text; using System.Drawing; using System.Collections.Generic; using System.Runtime.InteropServices; using System.Threading; using System.Windows.Forms;
public static class Desk {
  public struct R { public int L, T, X, B; }
  delegate bool Each(IntPtr w, IntPtr a);
  [DllImport("user32")] static extern bool EnumWindows(Each f, IntPtr a);
  [DllImport("user32")] static extern uint GetWindowThreadProcessId(IntPtr w, out uint p);
  [DllImport("user32")] static extern bool GetWindowRect(IntPtr w, out R r);
  [DllImport("user32")] static extern bool IsWindowVisible(IntPtr w);
  [DllImport("user32", CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr w, StringBuilder s, int n);
  [DllImport("user32", CharSet=CharSet.Unicode)] static extern int GetWindowText(IntPtr w, StringBuilder s, int n);
  [DllImport("user32")] public static extern bool PostMessage(IntPtr w, uint m, IntPtr a, IntPtr b);
  [DllImport("user32")] static extern void mouse_event(uint f, int x, int y, uint d, IntPtr e);
  [DllImport("user32")] public static extern void keybd_event(byte k, byte s, uint f, IntPtr e);
  [DllImport("user32")] public static extern bool SetProcessDPIAware();
  public class W { public IntPtr H; public string Class, Title; public R At; public bool Shown;
    public override string ToString() { return Class + " '" + Title + "' " + At.L + "," + At.T + " " + (At.X - At.L) + "x" + (At.B - At.T) + (Shown ? " shown" : " hidden"); } }
  public static W[] Windows(int pid) {
    var all = new List<W>();
    EnumWindows((h, a) => { uint p; GetWindowThreadProcessId(h, out p); if (p == pid) {
      var c = new StringBuilder(200); var t = new StringBuilder(200); GetClassName(h, c, 200); GetWindowText(h, t, 200);
      var w = new W { H = h, Class = c.ToString(), Title = t.ToString(), Shown = IsWindowVisible(h) }; GetWindowRect(h, out w.At); all.Add(w); } return true; }, IntPtr.Zero);
    return all.ToArray(); }
  // Windows Forms remembers the first size it saw
  [DllImport("user32")] static extern int GetSystemMetrics(int n);
  static Rectangle Whole() { return new Rectangle(0, 0, GetSystemMetrics(0), GetSystemMetrics(1)); }
  public static void Shoot(string to) { var s = Whole(); using (var b = new Bitmap(s.Width, s.Height)) { using (var g = Graphics.FromImage(b)) g.CopyFromScreen(0, 0, 0, 0, s.Size); b.Save(to); } }
  // Real input: injected moves, so that windows get their messages.
  public static void Move(int x, int y) { var s = Whole(); mouse_event(0x8001, (int)(((long)x * 65536 + s.Width / 2) / s.Width) + 1, (int)(((long)y * 65536 + s.Height / 2) / s.Height) + 1, 0, IntPtr.Zero); }
  public static void Down() { mouse_event(2, 0, 0, 0, IntPtr.Zero); }
  public static void Up() { mouse_event(4, 0, 0, 0, IntPtr.Zero); }
  public static void Glide(int x, int y, int x2, int y2) { for (int i = 1; i <= 20; i++) { Move(x + (x2 - x) * i / 20, y + (y2 - y) * i / 20); Thread.Sleep(30); } }
}
// Another program's window: a file to drag out of, and a place to drop one.
public static class Peer {
  public static volatile string Got = ""; public static volatile string Ended = "";
  static Form shown;
  public static void Leave() { shown.Invoke((Action)(() => shown.Hide())); }
  public static void Return() { shown.Invoke((Action)(() => shown.Show())); }
  public static void Start(string file) {
    var t = new Thread(() => {
      var f = new Form { TopMost = true, Text = "Peer", FormBorderStyle = FormBorderStyle.None, StartPosition = FormStartPosition.Manual, Location = new Point(480, 0), Size = new Size(540, 420), BackColor = Color.SteelBlue };
      var a = new Label { Text = "SOURCE", BackColor = Color.White, Bounds = new Rectangle(40, 40, 160, 90) };
      var b = new Label { Text = "TARGET", BackColor = Color.White, Bounds = new Rectangle(40, 200, 260, 160), AllowDrop = true };
      a.MouseDown += (s, e) => { Ended = a.DoDragDrop(new DataObject(DataFormats.FileDrop, new[] { file }), DragDropEffects.Copy).ToString(); };
      b.DragEnter += (s, e) => { e.Effect = DragDropEffects.Copy; };
      b.DragDrop += (s, e) => { var x = e.Data.GetData(DataFormats.FileDrop) as string[]; Got = x == null ? "nothing" : string.Join("|", x); };
      f.Controls.Add(a); f.Controls.Add(b); shown = f; Application.Run(f); });
    t.SetApartmentState(ApartmentState.STA); t.IsBackground = true; t.Start(); }
}
"@
[Desk]::SetProcessDPIAware() | Out-Null
$out = Join-Path (Get-Location) "build\test"
New-Item -ItemType Directory -Force $out | Out-Null
$script:bad = 0
function Check($what, $ok, $more = "") { if ($ok) { "ok    $what  $more" } else { "FAIL  $what  $more"; $script:bad++ } }
function Shoot($name) { [Desk]::Shoot((Join-Path $out "$name.png")) }
function Wait-For($seconds, $that) { $until = (Get-Date).AddSeconds($seconds); while ((Get-Date) -lt $until) { if (& $that) { return $true }; Start-Sleep -Milliseconds 200 }; return $false }
function Settings { [Desk]::Windows($app.Id) | Where-Object { $_.Title -like "*settings*" -and $_.Shown } }
function Close-Settings { Settings | ForEach-Object { [Desk]::PostMessage($_.H, 0x10, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null }; Wait-For 5 { -not (Settings) } }
function Cell { [Desk]::Windows($app.Id) | Where-Object { $_.Class -eq "MacrophageCell" } | Select-Object -First 1 }
function Picture($to) {
    $b = New-Object Drawing.Bitmap 1200, 800; $g = [Drawing.Graphics]::FromImage($b)
    $r = New-Object Drawing.Rectangle 0, 0, 1200, 800
    $g.FillRectangle((New-Object Drawing.Drawing2D.LinearGradientBrush $r, ([Drawing.Color]::Navy), ([Drawing.Color]::Orange), 30), $r)
    $f = New-Object Drawing.Font "Segoe UI", 30
    0..14 | ForEach-Object { $g.DrawString("A line of text in a screenshot, number $_", $f, [Drawing.Brushes]::White, 40, 50 * $_) }
    $g.Dispose(); $b.Save($to); $b.Dispose()
}
# Writes a picture the way a slow program does: in parts, with pauses, holding the file open.
function Slowly($to) {
    $all = Join-Path $env:TEMP "whole.png"; Picture $all; $x = [IO.File]::ReadAllBytes($all)
    $f = New-Object IO.FileStream $to, "Create", "Write", "ReadWrite"
    for ($i = 0; $i -lt 4; $i++) { $n = [int]($x.Length / 4); $f.Write($x, $i * $n, $(if ($i -eq 3) { $x.Length - 3 * $n } else { $n })); $f.Flush($true); Start-Sleep -Milliseconds 900 }
    $f.Close()
}
$pictures = [Environment]::GetFolderPath("MyPictures")
$shots = Join-Path $pictures "Screenshots"; $results = Join-Path $pictures "Macrophage"
New-Item -ItemType Directory -Force $shots | Out-Null
$photo = Join-Path $env:TEMP ("a photo " + [char]0xE9 + ".png"); Picture $photo
[Windows.Forms.Clipboard]::Clear()
"screen " + [Windows.Forms.Screen]::PrimaryScreen.Bounds + ", explorer " + [bool](Get-Process explorer -ErrorAction SilentlyContinue)
[Peer]::Start($photo); [Desk]::Move(900, 300)

$exe = Join-Path (Get-Location) "build\Macrophage\Macrophage.exe"
$app = Start-Process $exe -PassThru -RedirectStandardError "$out\err.txt" -RedirectStandardOutput "$out\out.txt"
$null = $app.Handle
Check "it starts" ((Wait-For 20 { Cell }) -and -not $app.HasExited)
Start-Sleep 3
[Desk]::Windows($app.Id) | ForEach-Object { "      $_" }
Shoot "1-start"   # the very first start shows the cell for a moment
Check "it hides again" (Wait-For 20 { -not (Cell).Shown })
Start-Sleep 1

$c0 = $app.TotalProcessorTime.TotalMilliseconds; Start-Sleep 10; $app.Refresh()
$c1 = $app.TotalProcessorTime.TotalMilliseconds; Check "it is idle while hidden" (($c1 - $c0) -lt 100) "$($c1 - $c0) ms of work in 10 s"

# A screenshot
$shot = Join-Path $shots "Screenshot 2026-12-30 101112.png"; Picture $shot
Start-Sleep -Milliseconds 1800; Shoot "2-eating"
Check "it comes out for a screenshot" (Cell).Shown "$(Cell)"
Check "the result is saved" (Wait-For 15 { Get-ChildItem $results -Filter "*.webp" -ErrorAction SilentlyContinue })
$one = Get-ChildItem $results -Filter "*.webp" | Select-Object -First 1
Check "the result is smaller" ($one.Length -lt (Get-Item $shot).Length) "$((Get-Item $shot).Length) -> $($one.Length) $($one.Name)"
Start-Sleep 5; Shoot "3-done"
$data = [Windows.Forms.Clipboard]::GetDataObject()
Check "it is on the clipboard" ($data.GetDataPresent("FileDrop")) ($data.GetFormats($false) -join ", ")
$image = [Windows.Forms.Clipboard]::GetImage(); Check "as a picture too" ($image -and $image.Width -eq 1200) "$($image.Size)"
Check "the original is kept" (Test-Path $shot)


# Point at it, then drag it out. Places are counted from the bottom left of the cell's window.
function At($x, $up) { $r = (Cell).At; return @(($r.L + $x), ($r.B - $up)) }
$small = At 118 250; $undo = At 390 247
# First with a quick hand: on to the small picture and off again, while the card is still growing.
[Desk]::Move($small[0], $small[1]); Start-Sleep -Milliseconds 120; [Desk]::Down(); Start-Sleep -Milliseconds 40
[Desk]::Glide($small[0], $small[1], 650, 290); Start-Sleep -Milliseconds 300; [Desk]::Up()
Check "a quick grab takes the picture, not the cell" (Wait-For 4 { [Peer]::Got -like "*$($one.Name)" }) ([Peer]::Got)
Check "and the cell stays in its corner" ("$(At 118 250)" -eq "$small")
$null = Wait-For 6 { -not (Cell).Shown }
[Peer]::Got = ""; $shot = Join-Path $shots "Screenshot 2026-12-30 111213.png"; Picture $shot
$null = Wait-For 15 { Get-ChildItem $results -Filter "*111213.webp" }; $one = Get-ChildItem $results -Filter "*111213.webp"; Start-Sleep 7
[Desk]::Move($small[0], $small[1]); Start-Sleep 1; Shoot "4-pointed-at"
$large = At 235 400
[Desk]::Glide($small[0], $small[1], $large[0], $large[1]); Start-Sleep -Milliseconds 300; [Desk]::Down(); Start-Sleep -Milliseconds 80
[Desk]::Glide($large[0], $large[1], 650, 290); Start-Sleep -Milliseconds 300; Shoot "5-dragging-out"; [Desk]::Up()
Check "it can be dragged into another program" (Wait-For 4 { [Peer]::Got -like "*$($one.Name)" }) ([Peer]::Got)

Check "it leaves once that is done" (Wait-For 6 { -not (Cell).Shown })

# Grab the picture while it is still coming out, about five seconds into the meal. The place is above
# where it hangs later, so this only works early; a try at the wrong moment touches nothing.
$early = At 118 290; $caught = $false; $n = 0
foreach ($after in 5250, 5000, 5500, 5250) {
    $n++; [Peer]::Got = ""; [Desk]::Move(900, 390)
    Picture (Join-Path $shots "Screenshot 2026-12-30 12130$n.png")
    $null = Wait-For 10 { (Cell).Shown }; Start-Sleep -Milliseconds $after
    [Desk]::Move($early[0], $early[1]); Start-Sleep -Milliseconds 40; [Desk]::Down(); Start-Sleep -Milliseconds 40
    [Desk]::Glide($early[0], $early[1], 650, 290); Start-Sleep -Milliseconds 300; [Desk]::Up()
    $caught = Wait-For 3 { [Peer]::Got -like "*12130$n.webp" }
    if ($caught) { break }
    $null = Wait-For 45 { -not (Cell).Shown }
}
Check "a picture still coming out can be dragged out" $caught "try $n, $([Peer]::Got)"
Check "and the cell leaves soon after" (Wait-For 5 { -not (Cell).Shown })
Check "from the corner it was in" ("$(At 118 290)" -eq "$early")

# Drag a picture in from a real Explorer window. The cell has to come out by itself.
$before = @(Get-ChildItem $results -Filter "*.webp").Count
$belly = At 120 120
[Peer]::Leave()
$folder = Join-Path $env:TEMP "photos"; New-Item -ItemType Directory -Force $folder | Out-Null
Move-Item -Force -LiteralPath $photo $folder
Start-Process explorer.exe $folder
$null = Wait-For 15 { (New-Object -ComObject Shell.Application).Windows() | Where-Object { $_.LocationName -eq "photos" } }
$view = (New-Object -ComObject Shell.Application).Windows() | Where-Object { $_.LocationName -eq "photos" } | Select-Object -First 1
$view.Left = 470; $view.Top = 0; $view.Width = 550; $view.Height = 480; $view.Document.CurrentViewMode = 1; Start-Sleep 2
$item = [Windows.Automation.AutomationElement]::FromHandle([IntPtr]$view.HWND).FindAll("Descendants", [Windows.Automation.Condition]::TrueCondition) | Where-Object { $_.Current.Name -like "a photo*" } | Select-Object -First 1
if (-not $item) { throw "no file to drag in Explorer" }
$b = $item.Current.BoundingRectangle; $ix = [int]($b.X + [Math]::Min(45, $b.Width / 2)); $iy = [int]($b.Y + $b.Height / 3)
"      the file is at $ix, $iy"
[Desk]::Move($ix, $iy); Start-Sleep -Milliseconds 300; [Desk]::Down(); [Desk]::Glide($ix, $iy, 500, 440)
# A busy Explorer now and then only starts the drag when the pointer moves again.
Check "it comes out while a file is dragged" (Wait-For 8 { [Desk]::Glide(500, 440, 520, 440); [Desk]::Glide(520, 440, 500, 440); (Cell).Shown }); Start-Sleep 1; Shoot "6-dragging-in"
[Desk]::Glide(500, 440, $belly[0], $belly[1]); Start-Sleep -Milliseconds 500; Shoot "6b-over"; [Desk]::Up()
Check "it eats a dragged picture" (Wait-For 12 { @(Get-ChildItem $results -Filter "*.webp").Count -gt $before }) (@(Get-ChildItem $results -Filter "*.webp" | ForEach-Object Name) -join ", ")
Check "the dragged file is still there" (@(Get-ChildItem $folder).Count -eq 1)
$view.Quit()
[Desk]::Move(900, 390); Start-Sleep 9; Shoot "7-eaten"   # the buttons come once the cell has settled
$many = @(Get-ChildItem $results -Filter "*.webp").Count

# Mark it up: cover a line, and undo that again
function Marks { [Desk]::Windows($app.Id) | Where-Object { $_.Title -like "*mark up*" -and $_.Shown } | Select-Object -First 1 }
$up = At 145 247
Check "the picture is on the clipboard before marking" ([Windows.Forms.Clipboard]::ContainsFileDropList())
[Desk]::Move($small[0], $small[1]); Start-Sleep 1; [Desk]::Glide($small[0], $small[1], $up[0], $up[1]); Start-Sleep -Milliseconds 300
[Desk]::Down(); Start-Sleep -Milliseconds 60; [Desk]::Up()
Check "mark up opens its window" (Wait-For 6 { Marks }) "$(Marks)"
Check "and takes the picture off the clipboard" (-not [Windows.Forms.Clipboard]::ContainsFileDropList() -and -not [Windows.Forms.Clipboard]::ContainsImage())
Start-Sleep 1; $r = (Marks).At
[Desk]::Move($r.L + 40, $r.T + 40); Start-Sleep -Milliseconds 200; [Desk]::Down(); [Desk]::Glide($r.L + 40, $r.T + 40, $r.L + 300, $r.T + 90); Start-Sleep -Milliseconds 200; [Desk]::Up()
Start-Sleep -Milliseconds 600; Shoot "7c-blurred"
foreach ($f in 0, 2) { [Desk]::keybd_event(0x0D, 0, $f, [IntPtr]::Zero) }
Check "Enter saves the covered picture" (Wait-For 8 { Get-ChildItem $results -Filter "*covered.webp" })
Check "and closes the window" (Wait-For 4 { -not (Marks) }); Start-Sleep 1
Check "only the covered one is on the clipboard" ("$([Windows.Forms.Clipboard]::GetFileDropList())" -like "*covered.webp") "$([Windows.Forms.Clipboard]::GetFileDropList())"
$image = [Windows.Forms.Clipboard]::GetImage(); Check "as a picture too, after marking" ($image -and $image.Width -eq 1200) "$($image.Size)"
if ($image) { $image.Save("$out\7d-clipboard.png") }
$up = At 390 275; [Desk]::Move(900, 390); Start-Sleep 1
[Desk]::Move($small[0], $small[1]); Start-Sleep 1; [Desk]::Glide($small[0], $small[1], $up[0], $up[1]); Start-Sleep -Milliseconds 300; Shoot "7e-covered"
[Desk]::Down(); Start-Sleep -Milliseconds 60; [Desk]::Up()
Check "undo takes the marks back" (Wait-For 5 { -not (Get-ChildItem $results -Filter "*covered.webp") -and @(Get-ChildItem $results -Filter "*.webp").Count -eq $many })
[Desk]::Move(900, 390); Start-Sleep 2
[Desk]::Move($small[0], $small[1]); Start-Sleep 1; [Desk]::Glide($small[0], $small[1], $undo[0], $undo[1]); Start-Sleep -Milliseconds 300; Shoot "7f-undo"
[Desk]::Down(); Start-Sleep -Milliseconds 60; [Desk]::Up()
Check "undo takes the result away" (Wait-For 5 { @(Get-ChildItem $results -Filter "*.webp").Count -eq $many - 1 }) "$many before"
[Desk]::Move(900, 390)

# Six at once, one of them no picture: they go in as one stack, and the newest three hang side by side
$null = Wait-For 45 { -not (Cell).Shown }
$before = @(Get-ChildItem $results).Count
$folder = Join-Path $env:TEMP "several"; New-Item -ItemType Directory -Force $folder | Out-Null
1..5 | ForEach-Object { Picture (Join-Path $folder "several $_.png") }; [IO.File]::WriteAllText((Join-Path $folder "no picture.png"), "words")
Start-Process explorer.exe $folder
$null = Wait-For 15 { (New-Object -ComObject Shell.Application).Windows() | Where-Object { $_.LocationName -eq "several" } }
$view = (New-Object -ComObject Shell.Application).Windows() | Where-Object { $_.LocationName -eq "several" } | Select-Object -First 1
$view.Left = 470; $view.Top = 0; $view.Width = 550; $view.Height = 480; $view.Document.CurrentViewMode = 1; Start-Sleep 2
$view.Document.Folder.Items() | ForEach-Object { $view.Document.SelectItem($_, 1) }; Start-Sleep 1
"      $($view.Document.SelectedItems().Count) files picked"
$item = [Windows.Automation.AutomationElement]::FromHandle([IntPtr]$view.HWND).FindAll("Descendants", [Windows.Automation.Condition]::TrueCondition) | Where-Object { $_.Current.Name -like "several 1*" } | Select-Object -First 1
$b = $item.Current.BoundingRectangle; $ix = [int]($b.X + [Math]::Min(45, $b.Width / 2)); $iy = [int]($b.Y + $b.Height / 3)
[Desk]::Move($ix, $iy); Start-Sleep -Milliseconds 300; [Desk]::Down(); [Desk]::Glide($ix, $iy, 500, 440)
$null = Wait-For 3 { (Cell).Shown }; Start-Sleep 1
[Desk]::Glide(500, 440, $belly[0], $belly[1]); Start-Sleep -Milliseconds 500; [Desk]::Up(); [Desk]::Move(900, 390)
Start-Sleep -Milliseconds 1500; Shoot "7g-stack"
Check "it takes in several at once" (Wait-For 15 { @(Get-ChildItem $results).Count -eq $before + 5 }) "$before before, $(@(Get-ChildItem $results).Count) after"
$view.Quit(); [Peer]::Return(); Start-Sleep 6; Shoot "7h-row"
$list = @([Windows.Forms.Clipboard]::GetFileDropList())
Check "all of them are on the clipboard" ($list.Count -eq 5 -and @($list | Where-Object { Test-Path -LiteralPath $_ }).Count -eq 5) ($list -join ", ")
$first = At 67 264; $second = At 175 264; $rest = At 390 264; $undo = At 390 317
[Desk]::Move($second[0], $second[1]); Start-Sleep 1; Shoot "7i-row-pointed-at"
[Peer]::Got = ""; [Desk]::Move($first[0], $first[1]); Start-Sleep -Milliseconds 80; [Desk]::Down(); Start-Sleep -Milliseconds 40
[Desk]::Glide($first[0], $first[1], 650, 290); Start-Sleep -Milliseconds 300; [Desk]::Up()
Check "one can be dragged out of the row" (Wait-For 4 { [Peer]::Got -eq $list[2] }) ([Peer]::Got)
[Desk]::Move(900, 390); Start-Sleep 2; Check "and the others stay" (Cell).Shown
[Desk]::Move($second[0], $second[1]); Start-Sleep 1; [Desk]::Glide($second[0], $second[1], $undo[0], $undo[1]); Start-Sleep -Milliseconds 300; Shoot "7j-row-undo"
[Desk]::Down(); Start-Sleep -Milliseconds 60; [Desk]::Up()
Check "undo takes away only that one" (Wait-For 5 { -not (Test-Path -LiteralPath $list[3]) -and @(Get-ChildItem $results).Count -eq $before + 4 })
Check "also from the clipboard" (Wait-For 3 { [Windows.Forms.Clipboard]::GetFileDropList().Count -eq 4 }) "$([Windows.Forms.Clipboard]::GetFileDropList())"
[Desk]::Move(900, 390); Start-Sleep 2; Shoot "7k-row-after-undo"
$copy = At 60 317; [Desk]::Move($first[0], $first[1]); Start-Sleep 1; [Desk]::Glide($first[0], $first[1], $copy[0], $copy[1]); Start-Sleep -Milliseconds 300
[Desk]::Down(); Start-Sleep -Milliseconds 60; [Desk]::Up()
Check "one of them can be copied" (Wait-For 5 { [Windows.Forms.Clipboard]::GetFileDropList().Count -eq 1 }) "$([Windows.Forms.Clipboard]::GetFileDropList())"
$image = [Windows.Forms.Clipboard]::GetImage(); Check "as a picture too, out of the row" ($image -and $image.Width -eq 1200) "$($image.Size)"
[Peer]::Leave(); [Desk]::Move(900, 390)

# The settings, with the shortcut
foreach ($f in 0, 2) { foreach ($k in 0x11, 0x12, 0x4D) { [Desk]::keybd_event($k, 0, $f, [IntPtr]::Zero) } }
Check "the shortcut opens the settings" (Wait-For 6 { [Desk]::Windows($app.Id) | Where-Object { $_.Title -like "*settings*" -and $_.Shown } })
Start-Sleep 2; Shoot "8-settings"
# The cell's icon: in the title bar, on the taskbar and on the program itself, seen up close
$r = (Settings | Select-Object -First 1).At; $w = [Windows.Forms.SystemInformation]::PrimaryMonitorSize
$b = New-Object Drawing.Bitmap 512, 384; $g = [Drawing.Graphics]::FromImage($b); $g.InterpolationMode = "NearestNeighbor"; $g.Clear("White")
$t = New-Object Drawing.Bitmap 48, 32; ([Drawing.Graphics]::FromImage($t)).CopyFromScreen($r.L + 4, $r.T, 0, 0, $t.Size); $g.DrawImage($t, 0, 0, 192, 128)
$k = New-Object Drawing.Bitmap 256, 48; ([Drawing.Graphics]::FromImage($k)).CopyFromScreen($w.Width / 2, $w.Height - 48, 0, 0, $k.Size); $g.DrawImage($k, 0, 192, 512, 96)
$e = [Drawing.Icon]::ExtractAssociatedIcon($app.Path).ToBitmap(); $g.DrawImage($e, 256, 0, 128, 128); $b.Save((Join-Path $out "8-icons.png"))
function Reds($b) { $n = 0; for ($y = 0; $y -lt $b.Height; $y++) { for ($x = 0; $x -lt $b.Width; $x++) { $c = $b.GetPixel($x, $y); if ($c.R -gt 120 -and $c.R -gt 2 * $c.G -and $c.R -gt 2 * $c.B) { $n++ } } }; $n }
Check "the title bar has the cell's icon" ((Reds $t) -gt 4) "$(Reds $t) red places"
Check "so does the program" ((Reds $e) -gt 20) "$(Reds $e) red places"
# How many places on the settings window differ between now and a second later
function Look { $r = (Settings | Select-Object -First 1).At; $b = New-Object Drawing.Bitmap ($r.X - $r.L), ($r.B - $r.T); $g = [Drawing.Graphics]::FromImage($b); $g.CopyFromScreen($r.L, $r.T, 0, 0, $b.Size); $g.Dispose(); $b }
$one = Look; Start-Sleep 1; $two = Look; $n = 0
for ($y = 0; $y -lt $one.Height; $y += 4) { for ($x = 0; $x -lt $one.Width; $x += 4) { if ($one.GetPixel($x, $y) -ne $two.GetPixel($x, $y)) { $n++ } } }
Check "the cell in the settings moves" ($n -gt 100) "$n places differ"
Check "the settings close" (Close-Settings); Start-Sleep 1
$second = Start-Process $exe -PassThru; $null = $second.Handle
Check "a second start leaves the first one alone" ($second.WaitForExit(8000) -and -not $app.HasExited) "exit code $($second.ExitCode)"
Check "and opens the settings" (Wait-For 6 { Settings }); Start-Sleep 2; Shoot "9-settings-again"
Check "they close again" (Close-Settings)
foreach ($n in 1..3) {   # closed in the middle of opening
    Start-Process $exe -Wait; $null = Wait-For 6 { Settings }; Start-Sleep -Milliseconds (250 * ($n - 1))
    Check "closing at once works, try $n" (Close-Settings); Start-Sleep 1
}
Shoot "9b-closed-at-once"
Check "it leaves after a while" (Wait-For 45 { -not (Cell).Shown }); Start-Sleep 1; Shoot "10-gone"
foreach ($f in 0, 2) { foreach ($k in 0x11, 0x12, 0x4D) { [Desk]::keybd_event($k, 0, $f, [IntPtr]::Zero) } }
Check "the settings open while it is hidden" (Wait-For 6 { Settings }); Start-Sleep 2; Shoot "11-settings-hidden"
Check "and close" (Close-Settings); Start-Sleep 1; Shoot "12-closed"
[Desk]::PostMessage((Cell).H, 0x10, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
Check "it quits" ($app.WaitForExit(6000))

# As a person opens it, with nowhere to write to: no console window may come with it
$b = [IO.File]::ReadAllBytes($exe)
$kind = [BitConverter]::ToUInt16($b, [BitConverter]::ToInt32($b, 60) + 92)
Check "the program is built without a console" ($kind -eq 2) "subsystem $kind"
$app = (New-Object -ComObject WScript.Shell).Exec("cmd /c start `"`" `"$exe`""); $app = $null
Check "it starts from cmd's start, as from Explorer" (Wait-For 20 { $script:app = Get-Process Macrophage -ErrorAction SilentlyContinue | Select-Object -First 1; $app -and (Cell) })
$null = $app.Handle; Start-Sleep 3
$held = @(Get-CimInstance Win32_Process -Filter "ParentProcessId = $($app.Id)" | ForEach-Object Name)
Check "no console belongs to it" ($held -notcontains "conhost.exe" -and $held -notcontains "OpenConsole.exe") ($held -join ", ")
Shoot "12b-no-console"
$bare = Join-Path $shots "Screenshot 2026-12-30 151617.png"; Picture $bare
Check "and it still catches a screenshot" (Wait-For 15 { Get-ChildItem $results -Filter "*151617*" })
[Desk]::PostMessage((Cell).H, 0x10, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
Check "and quits" ($app.WaitForExit(6000))
Check "a pipe gets the version" ((& $exe --version | Out-String).Trim() -match '^\d+\.\d+\.\d+$')
# In a terminal of its own, whose text is read back
$ask = Join-Path $env:TEMP "ask.ps1"; $said = Join-Path $env:TEMP "said.txt"
[IO.File]::WriteAllText($ask, @"
Start-Process -Wait -NoNewWindow '$exe' --version
Start-Process -Wait -NoNewWindow '$exe' '--convert C:\nothing.png'
`$u = `$Host.UI.RawUI; `$r = New-Object Management.Automation.Host.Rectangle 0, 0, 79, 20
`$c = `$u.GetBufferContents(`$r)
[IO.File]::WriteAllText('$said', ((0..20 | ForEach-Object { `$y = `$_; -join (0..79 | ForEach-Object { `$c[`$y, `$_].Character }) }) -join "``n"))
"@)
Start-Process conhost.exe "powershell -NoProfile -ExecutionPolicy Bypass -File `"$ask`""
$null = Wait-For 25 { Test-Path $said }; Start-Sleep 1
$text = if (Test-Path $said) { [IO.File]::ReadAllText($said) } else { "" }
Check "a terminal shows the version" ($text -match '\d+\.\d+\.\d+') (($text -split "`n" | ForEach-Object Trim | Where-Object { $_ }) -join " / ")
Check "and what went wrong" ($text -match "can't open that file")

# Again, with the original going to the Recycle Bin and the cell in the top right corner
$prefs = Join-Path $env:APPDATA "Macrophage"
New-Item -ItemType Directory -Force $prefs | Out-Null
[IO.File]::WriteAllText((Join-Path $prefs "choices.txt"), "auto 1`ndrag 1`ntrash 1`nbeside 0`ncorner 3`nlinger 30`ncopy 0`nskip 0`n")
$app = Start-Process $exe -PassThru -RedirectStandardError "$out\err2.txt"; $null = $app.Handle
Check "it starts again" (Wait-For 20 { Cell }); Start-Sleep 3
$shot2 = Join-Path $shots "Screenshot 2026-12-30 202122.png"; Slowly $shot2
Check "a slowly written screenshot is waited for, and the original goes to the Recycle Bin" (Wait-For 15 { -not (Test-Path $shot2) })
$bin = (New-Object -ComObject Shell.Application).Namespace(10)
Check "and is really in there" (@($bin.Items() | ForEach-Object Name) -like "*202122*")  (@($bin.Items() | ForEach-Object Name) -join ", ")
Start-Sleep 5; Shoot "13-top-right"; "      $(Cell)"
$r = (Cell).At
Check "it is in the top right corner" ($r.X -ge [Windows.Forms.Screen]::PrimaryScreen.WorkingArea.Right -and $r.T -le 0)
Stop-Process $app -ErrorAction SilentlyContinue
Check "a slow one came out whole" ([bool](Get-ChildItem $results -Filter "*202122*"))
# Marking up on a screen where everything is drawn larger, if this one can do that
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class Big {
  [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)] public struct Mode {
    [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string Name; public ushort V, D, Size, Extra; public uint Fields; public int X, Y; public uint O, F; public short C, Dup, YR, TT, Col;
    [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string Form; public ushort Px; public uint Bits, W, H, Fl, Hz, I1, I2, I3, I4, I5, I6, I7, I8; }
  [DllImport("user32", CharSet = CharSet.Unicode)] static extern bool EnumDisplaySettings(string d, int n, ref Mode m);
  [DllImport("user32", CharSet = CharSet.Unicode)] static extern int ChangeDisplaySettings(ref Mode m, uint f);
  [DllImport("user32")] static extern bool SystemParametersInfo(uint a, int b, IntPtr c, uint f);
  [DllImport("user32")] static extern IntPtr MonitorFromPoint(long p, uint f);
  [DllImport("shcore")] static extern int GetDpiForMonitor(IntPtr m, int t, out uint x, out uint y);
  // This script says it does not know about scaling, so ask as something that does
  [DllImport("user32")] static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
  public static uint Dpi() { SetThreadDpiAwarenessContext((IntPtr)(-4)); uint x, y; GetDpiForMonitor(MonitorFromPoint(0, 1), 0, out x, out y); return x; }
  public static string Go(uint w, uint h, int steps) {
    var m = new Mode(); m.Size = (ushort)Marshal.SizeOf(typeof(Mode)); EnumDisplaySettings(null, -1, ref m);
    m.W = w; m.H = h; m.Fields = 0x180000; int r = ChangeDisplaySettings(ref m, 0);
    bool k = SystemParametersInfo(0x9F, steps, IntPtr.Zero, 1); System.Threading.Thread.Sleep(3000);
    EnumDisplaySettings(null, -1, ref m); return r + " " + k + ", now " + m.W + "x" + m.H + " at " + Dpi() + " dpi"; }
}
"@
$null = [Big]::Dpi(); "      larger: $([Big]::Go(1920, 1080, 2))"
$dpi = [Big]::Dpi()
if ($dpi -gt 96) {
    $s = $dpi / 96
    [IO.File]::WriteAllText((Join-Path $prefs "choices.txt"), "auto 1`ndrag 1`ntrash 0`nbeside 0`ncorner 1`nlinger 30`ncopy 1`nskip 0`n")
    $app = Start-Process $exe -PassThru -RedirectStandardError "$out\err3.txt"; $null = $app.Handle
    # A picture that is there before it looks at the folder is left alone.
    $null = Wait-For 20 { (Get-Content -Raw "$out\err3.txt" -ErrorAction SilentlyContinue) -match "ready" }; $null = Wait-For 20 { -not (Cell).Shown }
    Picture (Join-Path $shots "Screenshot 2026-12-30 222324.png")
    $null = Wait-For 15 { Get-ChildItem $results -Filter "*222324.webp" }; Start-Sleep 8
    function Large($x, $up) { $r = (Cell).At; return @([int]($r.L + $x * $s), [int]($r.B - $up * $s)) }
    $a = Large 342 250; $b = Large 145 247
    [Desk]::Move($a[0], $a[1]); Start-Sleep 1; [Desk]::Glide($a[0], $a[1], $b[0], $b[1]); Start-Sleep -Milliseconds 300; Shoot "14-larger"
    [Desk]::Down(); Start-Sleep -Milliseconds 60; [Desk]::Up()
    Check "marking up opens on a scaled screen" (Wait-For 6 { Marks }) "$(Marks), scale $s, $(Cell)"
    Start-Sleep 1; $r = (Marks).At
    Check "in the corner, all of it on the screen" ($r.L -ge 0 -and $r.T -ge 0 -and [Math]::Abs((Cell).At.X - $r.X - 8 * $s) -le 3 -and [Math]::Abs((Cell).At.B - $r.B - 8 * $s) -le 3)
    [Desk]::Move($r.L + 40, $r.T + 40); Start-Sleep -Milliseconds 200; [Desk]::Down(); [Desk]::Glide($r.L + 40, $r.T + 40, $r.L + 400, $r.T + 120); Start-Sleep -Milliseconds 200; [Desk]::Up()
    Start-Sleep -Milliseconds 600; Shoot "15-larger-blurred"
    foreach ($f in 0, 2) { [Desk]::keybd_event(0x0D, 0, $f, [IntPtr]::Zero) }
    Check "and saves the covered picture there" (Wait-For 8 { Get-ChildItem $results -Filter "*222324 covered.webp" })
    Stop-Process $app -ErrorAction SilentlyContinue
}
"--- what it wrote"; Get-Content "$out\err.txt", "$out\err2.txt"
if ($bad) { "$bad failed"; exit 1 }
