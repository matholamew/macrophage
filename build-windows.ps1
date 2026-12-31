# Builds build\Macrophage\ (the program and its fonts). Needs Blood 0.0.28 on the path.
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot
foreach ($place in @("package.blood", ' version: "(.*)"'), @("update.blood", 'VERSION: str = "(.*)"')) {
    $found = (Select-String -Path $place[0] -Pattern $place[1] | Select-Object -First 1).Matches.Groups[1].Value
    if ($version -and $found -ne $version) { throw "$($place[0]) says $found instead of $version" }
    $version = $found
}
# Blood refuses a cache inside the package folder.
if (-not $env:BLOOD_CACHE_DIR) { $env:BLOOD_CACHE_DIR = Join-Path $env:LOCALAPPDATA "macrophage-build" }
blood test .
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
$app = "build\Macrophage"
New-Item -ItemType Directory -Force $app | Out-Null
blood build . --release -o "$app\Macrophage.exe"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
# Blood has no way to put an icon in a program, so it goes in afterwards.
& "$PSScriptRoot\tools\set-icon.ps1" "$app\Macrophage.exe" "windows\macrophage.ico"
Copy-Item -Recurse -Force fonts $app
# The licenses of what is built in ask to be handed on with it.
New-Item -ItemType Directory -Force "$app\licenses" | Out-Null
Copy-Item -Force LICENSE, THIRD_PARTY.txt "$app\licenses"
$blood = Split-Path (Split-Path (Get-Command blood).Source)
foreach ($name in "LICENSE", "THIRD-PARTY-NOTICES.md", "UNICODE-LICENSE.txt") {
    $from = Get-ChildItem $blood -Recurse -File -Filter $name | Select-Object -First 1
    if (-not $from) { throw "Blood's $name is not in $blood" }
    Copy-Item -Force $from.FullName "$app\licenses\Blood-$name"
}
