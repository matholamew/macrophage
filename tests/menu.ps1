# Right-clicks pictures in a real Explorer window and picks "Shrink with macrophage", with the app running and
# without. It uses the keyboard and the usual folders, so it is meant for a build machine.
$ErrorActionPreference = "Stop"
Set-Location (Split-Path $PSScriptRoot)
Add-Type -AssemblyName System.Windows.Forms, System.Drawing, UIAutomationClient, UIAutomationTypes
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

# By hand: Explorer's own menu, with the keys that open the full one.
Start-Process explorer.exe "/select,`"$mine\pick one.png`""
$null = Wait-For 15 { $shell.Windows() | Where-Object { $_.Document.Folder.Self.Path -eq $mine } }
Start-Sleep 3
[Windows.Forms.SendKeys]::SendWait("+{F10}"); Start-Sleep 2; Shoot "90-menu"
$desk = [Windows.Automation.AutomationElement]::RootElement
$is = New-Object Windows.Automation.PropertyCondition ([Windows.Automation.AutomationElement]::ControlTypeProperty), ([Windows.Automation.ControlType]::MenuItem)
$lines = @($desk.FindAll([Windows.Automation.TreeScope]::Descendants, $is) | Where-Object { $_.Current.Name -like "*macrophage*" })
Check "the line is in the menu on the screen" ($lines.Count -gt 0) (($lines | ForEach-Object { $_.Current.Name }) -join ", ")
if ($lines.Count) { $lines[0].GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke() }
$null = Wait-For 4 { Done "pick one*" }; Shoot "91-going-in"
Check "picking it shrinks that picture" (Wait-For 15 { (Done "pick one*") -eq 1 })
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
$had = Get-Content $choices -ErrorAction SilentlyContinue
"menu 0" | Set-Content -Encoding ascii $choices
$app = Start-Process $exe -PassThru
Check "switched off, it leaves the menu" ((Wait-For 20 { -not (Test-Path $root) }) -and -not (Offered "pick one.png"))
Stop-App
if ($had) { $had | Set-Content -Encoding ascii $choices } else { Remove-Item $choices }
if ($script:bad) { "$($script:bad) failed"; exit 1 }
