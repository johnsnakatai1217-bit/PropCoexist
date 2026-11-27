# Copied from AdCoexist (commit 4d2bc1c, tools/package.ps1) and changed for PropCoexist. Fix bugs in both copies.
# Builds the plugin and creates the release archive (dist/PropCoexist-<version>.zip), to be extracted into the game directory:
#   red4ext/plugins/PropCoexist/                          the DLL and the license files
#   bin/x64/plugins/cyber_engine_tweaks/mods/PropCoexist/ the settings screen (init.lua)
# Nothing is written to the game directory.
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

cmake --preset msvc-x64
if ($LASTEXITCODE -ne 0) { throw "cmake configure failed" }
cmake --build --preset release
if ($LASTEXITCODE -ne 0) { throw "cmake build failed" }

# Tests that run without the game. No archive is created if they fail
ctest --test-dir (Join-Path $root 'build') -C Release --output-on-failure
if ($LASTEXITCODE -ne 0) { throw "tests failed" }

# The version comes from project(... VERSION x.y.z ...) in CMakeLists.txt
$m = Select-String -Path (Join-Path $root 'CMakeLists.txt') -Pattern 'project\(PropCoexist VERSION (\d+\.\d+\.\d+)'
if (-not $m) { throw "version not found in CMakeLists.txt" }
$version = $m.Matches[0].Groups[1].Value

$stage = Join-Path $root 'build\stage'
$pluginDir = Join-Path $stage 'red4ext\plugins\PropCoexist'
$cetDir = Join-Path $stage 'bin\x64\plugins\cyber_engine_tweaks\mods\PropCoexist'
$dist = Join-Path $root 'dist'
$zip = Join-Path $dist "PropCoexist-$version.zip"

if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
New-Item -ItemType Directory -Force $pluginDir, $cetDir, $dist | Out-Null
Copy-Item (Join-Path $root 'build\Release\PropCoexist.dll') $pluginDir
Copy-Item (Join-Path $root 'LICENSE') (Join-Path $pluginDir 'LICENSE.txt')
Copy-Item (Join-Path $root 'THIRD_PARTY_NOTICES.txt') $pluginDir
Copy-Item (Join-Path $root 'cet\PropCoexist\init.lua') $cetDir
if (Test-Path $zip) { Remove-Item -Force $zip }

# Compress-Archive in PowerShell 5.1 writes \ as the separator, so use the tar (bsdtar) that comes with Windows
$tar = Join-Path $env:SystemRoot 'System32\tar.exe'
& $tar -a -c -f $zip -C $stage red4ext bin
if ($LASTEXITCODE -ne 0) { throw "zip creation failed" }

Write-Host "Created $zip"
& $tar -t -v -f $zip
