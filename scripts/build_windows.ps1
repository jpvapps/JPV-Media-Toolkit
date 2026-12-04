# Builds JPV Media Toolkit for Windows x64 (adapted from the JPV Video Editor
# 1.1.0 script: VS 2022 / CMake through Flutter, bundled FFmpeg DLLs,
# app-local Visual C++ runtime, Inno Setup installer, portable ZIP):
#   dist\JPVMediaToolkit_Setup.exe    (Inno Setup installer, per-user, no admin rights)
#   dist\JPVMediaToolkit_Portable.zip
# Requirements: Flutter 3.50+, Visual Studio 2022 with "Desktop development
# with C++", Inno Setup 6 (optional). FFmpeg (LGPL) is downloaded automatically.
param([switch]$SkipTests)
$ErrorActionPreference = 'Stop'
$root = Resolve-Path (Join-Path $PSScriptRoot '..')
$env:JMT_FFMPEG_DIR = & (Join-Path $PSScriptRoot 'fetch_ffmpeg_windows.ps1') | Select-Object -Last 1
Write-Host "FFmpeg: $env:JMT_FFMPEG_DIR"
Set-Location (Join-Path $root 'app')

Write-Host '==> Platform scaffolding (only adds missing files)'
flutter create --platforms=android,windows --org com.jpvapps --project-name jpv_media_toolkit . | Out-Null
if ($LASTEXITCODE -ne 0) { throw "flutter create failed: $LASTEXITCODE" }
Remove-Item -Force test\widget_test.dart -ErrorAction SilentlyContinue # generated Flutter template
Remove-Item -Recurse -Force android\app\src\main\kotlin\com\jpvapps\jpv_media_toolkit -ErrorAction SilentlyContinue
# window title and version resources
(Get-Content windows\runner\main.cpp) -replace 'L"jpv_media_toolkit"', 'L"JPV Media Toolkit"' | Set-Content windows\runner\main.cpp
$rc = 'windows\runner\Runner.rc'
(Get-Content $rc) -replace '"CompanyName", ".*"', '"CompanyName", "JPV Apps"' -replace '"FileDescription", ".*"', '"FileDescription", "JPV Media Toolkit"' `
  -replace '"ProductName", ".*"', '"ProductName", "JPV Media Toolkit"' -replace '"LegalCopyright", ".*"', '"LegalCopyright", "Copyright (C) 2026 Jose Prince Varghese / JPV Apps"' | Set-Content $rc

flutter pub get
if ($LASTEXITCODE -ne 0) { throw "flutter pub get failed: $LASTEXITCODE" }
if (-not $SkipTests) {
  Push-Location (Join-Path $root 'packages\media_toolkit')
  flutter pub get; if ($LASTEXITCODE -ne 0) { throw "flutter pub get failed: $LASTEXITCODE" }
  flutter test; if ($LASTEXITCODE -ne 0) { throw "flutter test failed: $LASTEXITCODE" }
  Pop-Location
}

Write-Host '==> Building'
flutter build windows --release
if ($LASTEXITCODE -ne 0) { throw "Windows build failed: $LASTEXITCODE" }
$rel = 'build\windows\x64\runner\Release'

# Visual C++ runtime next to the exe (app-local deployment of the files listed
# in Microsoft's redist.txt) so the app starts on a clean Windows installation.
$vsRoots = @()
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (Test-Path $vswhere) { $vsRoots += & $vswhere -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath }
$vsRoots += Get-ChildItem "${env:ProgramFiles}\Microsoft Visual Studio\*\*" -Directory -ErrorAction SilentlyContinue | ForEach-Object FullName
$vcredist = $vsRoots | ForEach-Object { Get-ChildItem "$_\VC\Redist\MSVC\*\x64\Microsoft.VC*.CRT" -Directory -ErrorAction SilentlyContinue } |
  Sort-Object FullName -Descending | Select-Object -First 1
if (-not $vcredist) { throw 'Visual C++ redistributable files not found (install the "Desktop development with C++" workload)' }
Copy-Item "$($vcredist.FullName)\*.dll" $rel -Force
Write-Host "VC runtime: $($vcredist.FullName)"

# every DLL the app and the engine need must be present
foreach ($d in @('jpv_media_toolkit.exe', 'jmt_engine.dll', 'avcodec-*.dll', 'avformat-*.dll', 'avfilter-*.dll', 'avutil-*.dll', 'swscale-*.dll', 'swresample-*.dll',
                 'vcruntime140.dll', 'vcruntime140_1.dll', 'msvcp140.dll', 'flutter_windows.dll')) {
  if (-not (Get-ChildItem (Join-Path $rel $d) -ErrorAction SilentlyContinue)) { throw "Missing $d in the release folder" }
}
# licence texts shipped with the app
$licDir = New-Item -ItemType Directory -Force (Join-Path $rel 'licenses')
foreach ($f in @('THIRD_PARTY_LICENSES.md', 'DEPENDENCY_LICENSE_REPORT.md', 'PRIVACY.md')) { Copy-Item (Join-Path $root "docs\$f") $rel -Force }
Copy-Item (Join-Path $env:JMT_FFMPEG_DIR 'LICENSE.txt') (Join-Path $rel 'FFMPEG_LICENSE.txt') -Force -ErrorAction SilentlyContinue
Copy-Item (Join-Path $env:JMT_FFMPEG_DIR 'licenses\*') $licDir -Force -ErrorAction SilentlyContinue

New-Item -ItemType Directory -Force ..\dist | Out-Null
Compress-Archive -Path "$rel\*" -DestinationPath ..\dist\JPVMediaToolkit_Portable.zip -Force

$iscc = "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe"
if (Test-Path $iscc) {
  & $iscc /Qp "/DSourceDir=$((Resolve-Path $rel).Path)" ..\installer\JPVMediaToolkit.iss
  if ($LASTEXITCODE -ne 0) { throw "Installer build failed: $LASTEXITCODE" }
} else {
  Write-Host 'Inno Setup not found: only the portable ZIP was created.'
}
Get-ChildItem ..\dist
