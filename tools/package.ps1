# Makes a zip of zRay to give to people: unzip it anywhere and run zRay.exe. Nothing to install.
#
#   powershell -ExecutionPolicy Bypass -File tools\package.ps1 [-Out <folder>] [-NoZip]
#
# It builds Release x64, then copies into <Out>\zRay: the program, SDL3.dll, FFmpeg's DLLs (for the dome video),
# world.json, the textures folder (with the video in it) and the licences of SDL and FFmpeg; then zips that folder
# to <Out>\zRay.zip. The program has the C++ runtime built in, and works out at start which instructions the
# processor has, so it needs only 64-bit Windows 10 or 11.
param(
    [string]$Out = (Join-Path $PSScriptRoot "..\..\share"),
    [switch]$NoZip
)
$ErrorActionPreference = "Stop"
$repo = Resolve-Path (Join-Path $PSScriptRoot "..")
$ffmpeg = "C:\Libs\ffmpeg"
$sdl = "C:\Libs\SDL3-3.4.22"
$msbuild = "C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\amd64\MSBuild.exe"

Write-Host "Building..."
& $msbuild (Join-Path $repo "Ray_2025.sln") -t:Build -p:Configuration=Release -p:Platform=x64 -m -nologo -v:minimal | Out-Null
if ($LASTEXITCODE -ne 0) { throw "The build failed." }

New-Item -ItemType Directory -Force $Out | Out-Null
$dest = Join-Path (Resolve-Path $Out) "zRay"
if (Test-Path $dest) { Remove-Item -Recurse -Force $dest }
New-Item -ItemType Directory -Force $dest | Out-Null

Copy-Item (Join-Path $repo "x64\Release\Ray_2025.exe") (Join-Path $dest "zRay.exe")
Copy-Item (Join-Path $repo "x64\Release\SDL3.dll") $dest
foreach ($d in "avformat-63", "avcodec-63", "avutil-61", "swscale-10", "swresample-7") { Copy-Item (Join-Path $ffmpeg "bin\$d.dll") $dest }
Copy-Item (Join-Path $repo "world.json") $dest
if (Test-Path (Join-Path $repo "models")) { Copy-Item (Join-Path $repo "models") $dest -Recurse }

# Textures, and the video, which the world file looks for in textures\. Not Windows' thumbnail caches.
Copy-Item (Join-Path $repo "textures") $dest -Recurse
Get-ChildItem $dest -Recurse -Force -Include "Thumbs.db", "desktop.ini" | Remove-Item -Force
$video = @(Get-ChildItem (Join-Path $dest "textures") -Filter *.mp4)
if ($video.Count -eq 0 -and (Test-Path (Join-Path $repo "..\planetarium.mp4"))) { Copy-Item (Join-Path $repo "..\planetarium.mp4") (Join-Path $dest "textures") }

$lic = Join-Path $dest "licences"
New-Item -ItemType Directory -Force $lic | Out-Null
Copy-Item (Join-Path $ffmpeg "LICENSE.txt") (Join-Path $lic "FFmpeg.txt")
Copy-Item (Join-Path $sdl "LICENSE.txt") (Join-Path $lic "SDL.txt")
Copy-Item (Join-Path $repo "CREDITS.md") (Join-Path $lic "Credits.txt")		# must go with the models

@"
zRay: a ray tracer that runs on the processor, in real time.

Run zRay.exe. Nothing to install: keep the files together in this folder.

  Click in the window      look around with the mouse (Esc lets it go)
  W A S D or arrow keys    walk (Shift faster, Ctrl slower)
  Left click               use what the dot is on: the turbolift's buttons, ADD KRILL
  Hold the left button     take hold of a ball or block and pull it about
  Tab                      all the keys and settings
  F1                       jump to the next place
  F2 to F12                switch the features on and off, to compare
  , and .                  hold to change the time of day
  Alt+Enter                full screen

Needs 64-bit Windows 10 or 11. Faster with more processor cores; the graphics card isn't used for drawing.

The dome's video plays with FFmpeg (licences\FFmpeg.txt: LGPL; its source is at https://ffmpeg.org).
Windows and input by SDL (licences\SDL.txt).
The marble David: "Head of Michelangelo's David, Optimised" by nebulousflynn, CC BY 4.0,
https://zenodo.org/records/21529251, from a CC0 scan by SMK - Statens Museum for Kunst (licences\Credits.txt).
"@ | Set-Content -Encoding utf8 (Join-Path $dest "README.txt")

$mb = [math]::Round(((Get-ChildItem $dest -Recurse | Measure-Object Length -Sum).Sum) / 1MB)
Write-Host "Folder: $dest ($mb MB)"

if (-not $NoZip) {
    $zip = Join-Path (Resolve-Path $Out) "zRay.zip"
    if (Test-Path $zip) { Remove-Item -Force $zip }
    Write-Host "Zipping..."
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [System.IO.Compression.ZipFile]::CreateFromDirectory($dest, $zip, [System.IO.Compression.CompressionLevel]::Optimal, $true)
    $zmb = [math]::Round((Get-Item $zip).Length / 1MB)
    Write-Host "Zip: $zip ($zmb MB)"
}
