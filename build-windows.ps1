# Builds build\Macrophage\ (the program and its fonts). Needs Blood 0.0.28 on the path.
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot
# Blood refuses a cache inside the package folder.
if (-not $env:BLOOD_CACHE_DIR) { $env:BLOOD_CACHE_DIR = Join-Path $env:LOCALAPPDATA "macrophage-build" }
blood test .
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
$app = "build\Macrophage"
New-Item -ItemType Directory -Force $app | Out-Null
blood build . --release -o "$app\Macrophage.exe"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Copy-Item -Recurse -Force fonts $app
Copy-Item -Force THIRD_PARTY.txt $app
