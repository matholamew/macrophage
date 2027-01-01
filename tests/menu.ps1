# Right-clicks pictures in a real Explorer window and picks "Shrink with macrophage", with the app running and
# without. It uses the keyboard and the usual folders, so it is meant for a build machine.
$ErrorActionPreference = "Stop"
Set-Location (Split-Path $PSScriptRoot)
Add-Type -AssemblyName System.Windows.Forms, System.Drawing, UIAutomationClient, UIAutomationTypes
Add-Type -Name Dpi -Namespace Mg -MemberDefinition '[DllImport("user32")] public static extern bool SetProcessDPIAware();'; [Mg.Dpi]::SetProcessDPIAware() | Out-Null
$out = Join-Path (Get-Location) "build\test"; New-Item -ItemType Directory -Force $out | Out-Null
$script:bad = 0
function Check($what, $ok, $more = "") { if ($ok) { "ok    $what  $more" } else { "FAIL  $what  $more"; $script:bad++ } }
function Wait-For($seconds, $that) { $until = (Get-Date).AddSeconds($seconds); while ((Get-Date) -lt $until) { if (& $that) { return $true }; Start-Sleep -Milliseconds 200 }; return $false }
function Shoot($name) { $s = [Windows.Forms.Screen]::PrimaryScreen.Bounds; $b = New-Object Drawing.Bitmap $s.Width, $s.Height; $g = [Drawing.Graphics]::FromImage($b); $g.CopyFromScreen(0, 0, 0, 0, $s.Size); $b.Save((Join-Path $out "$name.png")); $g.Dispose(); $b.Dispose() }
function Done($like) { @(Get-ChildItem $results -Filter $like -ErrorAction SilentlyContinue).Count }
function Stop-App { Get-Process Macrophage -ErrorAction SilentlyContinue | Stop-Process -Force; $null = Wait-For 10 { -not (Get-Process Macrophage -ErrorAction SilentlyContinue) } }
$exe = Join-Path (Get-Location) "build\Macrophage\Macrophage.exe"
$results = Join-Path ([Environment]::GetFolderPath("MyPictures")) "Macrophage"
$mine = Join-Path $env:TEMP "menu test"; Remove-Item -Recurse -Force $mine -ErrorAction SilentlyContinue; New-Item -ItemType Directory $mine | Out-Null
foreach ($n in "one", "two a", "two b", ("two c " + [char]0xE9), "late") {
    $b = New-Object Drawing.Bitmap 900, 600; $g = [Drawing.Graphics]::FromImage($b); $g.Clear([Drawing.Color]::DarkOrange)
    $g.DrawString($n, (New-Object Drawing.Font "Segoe UI", 90), [Drawing.Brushes]::White, 40, 200); $g.Dispose(); $b.Save("$mine\pick $n.png"); $b.Dispose()
}
"words" | Set-Content "$mine\words.txt"
$mine = (Get-Item $mine).FullName
$shell = New-Object -ComObject Shell.Application
$root = "HKCU:\Software\Classes\SystemFileAssociations\.png\shell\macrophage"
function Item($name) { $shell.NameSpace($mine).ParseName($name) }
function Offered($name) { [bool](@((Item $name).Verbs() | ForEach-Object { $_.Name -replace "&" }) -contains "Shrink with macrophage") }

Stop-App
$app = Start-Process $exe -PassThru
Check "it puts itself in the menu" (Wait-For 20 { Test-Path "$root\DropTarget" })
Check "pictures offer it" (Offered "pick one.png")
Check "other files do not" (-not (Offered "words.txt"))
Start-Sleep 9

# By hand: Explorer's own menu. Windows 11 has a short one first, and this line is behind "Show more options".
Start-Process explorer.exe "`"$mine`""
function Window { $shell.Windows() | Where-Object { $_.LocationName -eq "menu test" } | Select-Object -First 1 }
Check "Explorer opens" (Wait-For 20 { Window })
Start-Sleep 2; $w = Window
if ($w) { $w.Document.SelectItem($w.Document.Folder.ParseName("pick one.png"), 29); Start-Sleep 1 }
[Windows.Forms.SendKeys]::SendWait("+{F10}"); Start-Sleep 2; Shoot "89-short-menu"
$desk = [Windows.Automation.AutomationElement]::RootElement
$is = New-Object Windows.Automation.PropertyCondition ([Windows.Automation.AutomationElement]::ControlTypeProperty), ([Windows.Automation.ControlType]::MenuItem)
function Lines($like) { @($desk.FindAll([Windows.Automation.TreeScope]::Descendants, $is) | Where-Object { $_.Current.Name -like $like }) }
$more = Lines "Show more options*"
if ($more.Count) { $more[0].GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke(); Start-Sleep 2 }
Shoot "90-menu"
# The full menu is of the old kind, which UI Automation cannot read, but Windows tells its lines and which one is lit.
Add-Type -Namespace Mg -Name Menu -MemberDefinition @'
[DllImport("user32", CharSet=CharSet.Unicode)] static extern IntPtr FindWindowExW(IntPtr p, IntPtr after, string c, string t);
[DllImport("user32")] static extern bool IsWindowVisible(IntPtr w);
[DllImport("user32")] static extern IntPtr SendMessageW(IntPtr w, uint m, IntPtr a, IntPtr b);
[DllImport("user32")] static extern int GetMenuItemCount(IntPtr m);
[DllImport("user32")] static extern uint GetMenuState(IntPtr m, uint i, uint by);
[DllImport("user32", CharSet=CharSet.Unicode)] static extern int GetMenuStringW(IntPtr m, uint i, System.Text.StringBuilder s, int n, uint by);
public static string[] Lines() {
    var all = new System.Collections.Generic.List<string>();
    for (IntPtr w = IntPtr.Zero; (w = FindWindowExW(IntPtr.Zero, w, "#32768", null)) != IntPtr.Zero;) {
        if (!IsWindowVisible(w)) continue;
        IntPtr m = SendMessageW(w, 0x1E1, IntPtr.Zero, IntPtr.Zero);
        for (uint i = 0; (int)i < GetMenuItemCount(m); i++) {
            var s = new System.Text.StringBuilder(200); GetMenuStringW(m, i, s, 200, 0x400);
            all.Add(((GetMenuState(m, i, 0x400) & 0x80) != 0 ? "> " : "  ") + s.ToString().Replace("&", ""));
        }
    }
    return all.ToArray();
}
'@
$lines = [Mg.Menu]::Lines(); "MENU " + ($lines -join " | ")
Check "the line is in the menu on the screen" ($lines -match "^..Shrink with macrophage$")
for ($i = 0; $i -lt 30 -and -not ([Mg.Menu]::Lines() -match "^> Shrink with macrophage$"); $i++) { [Windows.Forms.SendKeys]::SendWait("{DOWN}"); Start-Sleep -Milliseconds 150 }
"MENU lit after $i"; Shoot "90b-lit"
if ($i -lt 30) { [Windows.Forms.SendKeys]::SendWait("{ENTER}") }
$null = Wait-For 4 { Done "pick one*" }; Shoot "91-going-in"
Check "picking the line on the screen shrinks that picture" (Wait-For 15 { (Done "pick one*") -eq 1 })
[Windows.Forms.SendKeys]::SendWait("{ESC}"); Start-Sleep 7

# Several at once.
$some = $shell.NameSpace($mine).Items(); $some.Filter(0x40, "pick two*.png")
Check "three are chosen" ($some.Count -eq 3); $some.InvokeVerbEx("macrophage")
Check "several go in together" (Wait-For 20 { (Done "pick two*") -eq 3 }) "$(Done 'pick two*')"
Start-Sleep 7; Shoot "92-several"
Check "all of them are on the clipboard" ([Windows.Forms.Clipboard]::GetFileDropList().Count -eq 3)
Check "still one macrophage" (@(Get-Process Macrophage).Count -eq 1)
Check "no settings window" (-not ((Get-Process Macrophage).MainWindowTitle -like "*settings*"))

# Not running: Windows starts it.
Stop-App
(Item "pick late.png").InvokeVerb("macrophage")
Check "it starts for a picture when it was not running" (Wait-For 40 { (Done "pick late*") -eq 1 })
Check "the originals are kept" (@(Get-ChildItem $mine -Filter *.png).Count -eq 5)

# Switched off in the settings.
Stop-App
$choices = Join-Path $env:APPDATA "Macrophage\choices.txt"
$had = Get-Content -Raw $choices -ErrorAction SilentlyContinue
[IO.File]::WriteAllText($choices, "menu 0`n")
$app = Start-Process $exe -PassThru
Check "switched off, it leaves the menu" ((Wait-For 20 { -not (Test-Path $root) }) -and -not (Offered "pick one.png"))
Stop-App
if ($had) { [IO.File]::WriteAllText($choices, $had) } else { Remove-Item $choices }
if ($script:bad) { "$($script:bad) failed"; exit 1 }
