# Converts photos the way an iPhone makes them, with the built program. With -Missing the computer has no
# reader for them, and the program has to say which part to get.
param([string]$Exe, [switch]$Missing)
$ErrorActionPreference = "Stop"
Set-Location (Split-Path $PSScriptRoot)
Add-Type -AssemblyName System.Drawing
$dir = (Join-Path $env:TEMP "macrophage-heic") -replace "\\", "/"   # as Blood writes paths
New-Item -ItemType Directory -Force "$dir/data" | Out-Null
# The photo from the tests in Blood: red and green over blue and white, 96 by 64, stored on its side.
$hex = [regex]::Match((Get-Content photo_tests.blood -Raw), 'SIDEWAYS: str = "([0-9a-f]+)"').Groups[1].Value
[IO.File]::WriteAllBytes("$dir/photo.heic", [byte[]]($hex -split '(..)' | Where-Object { $_ } | ForEach-Object { [Convert]::ToByte($_, 16) }))
$bad = 0
foreach ($form in "jpg", "png", "same") {
    [IO.File]::WriteAllText("$dir/data/settings.txt", "0`n$form 0 100 90 0`n")
    $p = Start-Process $Exe -ArgumentList "--data", "$dir/data", "--convert", "$dir/photo.heic" -PassThru -Wait -RedirectStandardError "$dir/said.txt" -RedirectStandardOutput "$dir/out.txt"
    $said = "$(Get-Content "$dir/said.txt" -Raw)".Trim(); "$form, exit code $($p.ExitCode): $said"
    if ($Missing) { if ($p.ExitCode -ne 1 -or $said -notlike "heic needs*Extensions*store*") { $bad++; "FAIL  it has to say what is missing" }; continue }
    if ($p.ExitCode -ne 0) { $bad++; "FAIL"; continue }
    $file = ($said -replace ': \d.*$', ''); $b = New-Object Drawing.Bitmap $file
    $seen = "$($b.Width)x$($b.Height)"
    foreach ($q in @(12, 12, 220, 30, 30), @(84, 12, 30, 200, 30), @(12, 52, 30, 30, 220), @(84, 52, 240, 240, 240)) {
        $c = $b.GetPixel($q[0], $q[1]); $seen += " $($c.R),$($c.G),$($c.B)"
        if ([Math]::Abs($c.R - $q[2]) -gt 45 -or [Math]::Abs($c.G - $q[3]) -gt 45 -or [Math]::Abs($c.B - $q[4]) -gt 45) { $bad++; "FAIL  the colour at $($q[0]), $($q[1])" }
    }
    if ($b.Width -ne 96 -or $b.Height -ne 64) { $bad++; "FAIL  it lies on its side" }
    if ($b.PropertyIdList -notcontains 34675) { $bad++; "FAIL  no colour profile" }
    if ($b.PropertyIdList -contains 34853) { $bad++; "FAIL  it still says where it was taken" }
    "      $seen"; $b.Dispose()
}
if (-not $Missing) {   # a damaged one is not the computer's fault
    [IO.File]::WriteAllBytes("$dir/broken.heic", [IO.File]::ReadAllBytes("$dir/photo.heic")[0..299])
    $p = Start-Process $Exe -ArgumentList "--data", "$dir/data", "--convert", "$dir/broken.heic" -PassThru -Wait -RedirectStandardError "$dir/said.txt" -RedirectStandardOutput "$dir/out.txt"
    $said = "$(Get-Content "$dir/said.txt" -Raw)".Trim(); "damaged, exit code $($p.ExitCode): $said"
    if ($p.ExitCode -ne 1 -or $said -notlike "can't read*") { $bad++; "FAIL" }
}
# Whether Windows shows the date that a result keeps. It has to for a JPG; the others are only told.
$hex = [regex]::Match((Get-Content photo_tests.blood -Raw), 'DATED: str = "([0-9a-f]+)"').Groups[1].Value
[IO.File]::WriteAllBytes("$dir/dated.jpg", [byte[]]($hex -split '(..)' | Where-Object { $_ } | ForEach-Object { [Convert]::ToByte($_, 16) }))
foreach ($form in "jpg", "png", "webp") {
    [IO.File]::WriteAllText("$dir/data/settings.txt", "0`n$form 0 100 90 0`n")
    Start-Process $Exe -ArgumentList "--data", "$dir/data", "--convert", "$dir/dated.jpg" -Wait -RedirectStandardError "$dir/said.txt" -RedirectStandardOutput "$dir/out.txt"
    $file = (Get-Item ("$(Get-Content "$dir/said.txt" -Raw)".Trim() -replace ': \d.*$', ''))
    $it = (New-Object -ComObject Shell.Application).Namespace($file.DirectoryName).ParseName($file.Name)
    $day = $it.ExtendedProperty("System.Photo.DateTaken"); $place = $it.ExtendedProperty("System.GPS.Latitude")
    "$form, Windows says it was taken: $day, at: $place"
    if ($form -eq "jpg" -and "$day" -notlike "*2024*") { $bad++; "FAIL  the date does not show" }
    if ($place) { $bad++; "FAIL  the place shows" }
}
if ($bad) { throw "$bad wrong" }
