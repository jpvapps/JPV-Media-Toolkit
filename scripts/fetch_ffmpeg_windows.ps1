# Downloads the LGPL shared FFmpeg build for Windows x64 (BtbN/FFmpeg-Builds,
# GitHub releases) into third_party\ffmpeg-win64 and prints the folder.
# The engine links against it and the DLLs are bundled with the app.
# Adapted from JPV Video Editor 1.1.0 (same source, checksum pinning and GPL
# refusal). Default: the FFmpeg 8.0 release branch, the version the engine is
# developed and tested against (JPV Video Editor 1.1.0 uses BtbN "master";
# align both before they share one process in Super Media Player - see
# INTEGRATION_GUIDE.md). BtbN's LGPL builds include OpenH264, libvpx, dav1d,
# aom, SVT-AV1, LAME and Opus, plus NVENC / QSV / AMF / Media Foundation.
#
# Reproducible builds: pass -Tag (a dated BtbN release such as
# autobuild-2025-10-31-12-58), -Asset and -Sha256. The SHA-256 of what was
# downloaded is always written to ffmpeg-sha256.txt, and the exact FFmpeg
# configuration (the list of included libraries, for the licence report) to
# licenses\ffmpeg-buildconf.txt.
param([string]$Dest = (Join-Path $PSScriptRoot '..\third_party\ffmpeg-win64'),
      [string]$Tag = $(if ($env:JMT_FFMPEG_WIN_TAG) { $env:JMT_FFMPEG_WIN_TAG } else { 'latest' }),
      [string]$Asset = $(if ($env:JMT_FFMPEG_WIN_ASSET) { $env:JMT_FFMPEG_WIN_ASSET } else { 'ffmpeg-n8.0-latest-win64-lgpl-shared-8.0.zip' }),
      [string]$Sha256 = $env:JMT_FFMPEG_WIN_SHA256)
$ErrorActionPreference = 'Stop'
if (Test-Path (Join-Path $Dest 'include\libavcodec\avcodec.h')) { Write-Output (Resolve-Path $Dest).Path; return }
$url = "https://github.com/BtbN/FFmpeg-Builds/releases/download/$Tag/$Asset"
$zip = Join-Path $env:TEMP $Asset
Write-Host "Downloading $url"
Invoke-WebRequest -Uri $url -OutFile $zip -UseBasicParsing
$hash = (Get-FileHash -Algorithm SHA256 $zip).Hash.ToLower()
Write-Host "SHA-256 $hash"
if ($Sha256 -and $hash -ne $Sha256.ToLower()) { throw "Checksum mismatch for $Asset (expected $Sha256, got $hash)" }
if (-not $Sha256) { Write-Warning 'No -Sha256 given: the download is not pinned (set JMT_FFMPEG_WIN_TAG / _ASSET / _SHA256 for release builds).' }
$tmp = Join-Path $env:TEMP 'ffmpeg-win64-extract'
Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
Expand-Archive $zip -DestinationPath $tmp
$inner = Get-ChildItem $tmp -Directory | Select-Object -First 1
New-Item -ItemType Directory -Force (Split-Path $Dest) | Out-Null
Remove-Item -Recurse -Force $Dest -ErrorAction SilentlyContinue
Move-Item $inner.FullName $Dest
# Keep the build's license text next to the libraries (LGPL obligations)
Copy-Item (Join-Path $Dest 'LICENSE.txt') (Join-Path $Dest 'FFMPEG_LICENSE.txt') -ErrorAction SilentlyContinue
"$Tag/$Asset $hash" | Set-Content (Join-Path $Dest 'ffmpeg-sha256.txt')
# the libraries actually included in this build (licence report)
$lic = New-Item -ItemType Directory -Force (Join-Path $Dest 'licenses')
$exe = Join-Path $Dest 'bin\ffmpeg.exe'
if (Test-Path $exe) {
  & $exe -hide_banner -buildconf | Set-Content (Join-Path $lic 'ffmpeg-buildconf.txt')
  if (Select-String -Path (Join-Path $lic 'ffmpeg-buildconf.txt') -Pattern '--enable-gpl|--enable-nonfree' -Quiet) { throw 'This FFmpeg build is GPL / non-free - use an LGPL build' }
}
Write-Output (Resolve-Path $Dest).Path
