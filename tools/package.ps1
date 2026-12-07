<#
  package.ps1 - the portable release: one folder (and its zip) that runs from anywhere, installs nothing and keeps
  everything inside itself (portable.txt: saves, settings, caches and logs in user\; src/user_dir.cpp, launcher Paths).

      powershell -ExecutionPolicy Bypass -File tools\package.ps1 [-Version 0.4.0-beta] [-NoBuild]

  Builds pgr3.exe (build\rel, the Vulkan build: ninja, already configured) unless -NoBuild, publishes the launcher
  self-contained (no .NET install needed; single exe plus Photino's two native DLLs, nothing unpacked to %TEMP%) and
  writes out\release\PGR3-ReGPU-<version>-win-x64\ and out\release\PGR3-ReGPU-<version>-win-x64.zip.

  No game data goes in: no disc files, and the launcher is built without the game's title icon (-p:Pgr3NoGameIcon);
  the packaged launcher makes that icon from the player's own default.xex on first run (launcher GameIcon.cs).
#>
param(
  [string]$Version = "0.4.0-beta",
  [switch]$NoBuild
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$rel = Join-Path $root "build\rel"
$name = "PGR3-ReGPU-$Version-win-x64"
$outDir = Join-Path $root "out\release"
$pkg = Join-Path $outDir $name
$zip = "$pkg.zip"

# ---- the game
$cache = Get-Content (Join-Path $rel "CMakeCache.txt") -ErrorAction Stop
if (-not ($cache -match '^PGR3_REGPU_DIR:PATH=.*ReGPU-vk$')) { throw "build\rel isn't the Vulkan build (PGR3_REGPU_DIR is not thirdparty/ReGPU-vk)." }
if (-not $NoBuild) {
  if (Get-Process pgr3 -ErrorAction SilentlyContinue) { throw "pgr3.exe is running: close the game before building." }
  cmd /c "`"$root\tools\vcenv.cmd`" ninja -C `"$rel`" pgr3"
  if ($LASTEXITCODE -ne 0) { throw "the game build failed" }
}
$gameFiles = @("pgr3.exe", "dxcompiler.dll", "dxil.dll", "amd_fidelityfx_loader_vk.dll", "amd_fidelityfx_upscaler_vk.dll",
  "avcodec-62.dll", "avformat-62.dll", "avutil-60.dll", "swresample-6.dll", "SDL3.dll")
foreach ($f in $gameFiles) { if (-not (Test-Path (Join-Path $rel $f))) { throw "build\rel\$f is missing." } }

# ---- the folder
if (Test-Path $pkg) { Remove-Item -Recurse -Force $pkg }
if (Test-Path $zip) { Remove-Item -Force $zip }
New-Item -ItemType Directory -Force $pkg, "$pkg\game", "$pkg\licenses" | Out-Null
foreach ($f in $gameFiles) { Copy-Item (Join-Path $rel $f) $pkg }
if (Test-Path (Join-Path $rel "openxr_loader.dll")) { Copy-Item (Join-Path $rel "openxr_loader.dll") $pkg } # (a build with VR)

# ---- the launcher: self-contained, one exe (compressed) + Photino.Native.dll + WebView2Loader.dll + wwwroot
$dotnet = (Get-Command dotnet -ErrorAction SilentlyContinue).Source
if (-not $dotnet) { $dotnet = "C:\Program Files\dotnet\dotnet.exe" }
$numeric = ($Version -split '-')[0]
& $dotnet publish (Join-Path $root "launcher\PGR3Launcher") -c Release -r win-x64 --self-contained true --nologo -v q `
  -p:PublishSingleFile=true -p:IncludeNativeLibrariesForSelfExtract=false -p:EnableCompressionInSingleFile=true `
  -p:DebugType=none -p:Pgr3NoGameIcon=true -p:Version=$numeric -p:InformationalVersion=$Version -o $pkg
if ($LASTEXITCODE -ne 0) { throw "the launcher publish failed" }
Get-ChildItem $pkg -Filter *.pdb | Remove-Item
if (Test-Path "$pkg\pgr3.ico") { throw "the game's icon got into the package" }
if (Test-Path "$pkg\wwwroot\title.png") { throw "the game's title image got into the package" }

# ---- portable marker, readmes, licences
Set-Content -Encoding ascii "$pkg\portable.txt" @"
This file makes PGR3 ReGPU portable: saves, settings, shader caches and logs go in the user folder beside it
(created on first start), never in Documents or AppData. Delete it to use Documents\pgr3 instead.
"@
Set-Content -Encoding ascii "$pkg\game\PUT THE GAME HERE.txt" @"
Put the files of your own Project Gotham Racing 3 disc (Europe, title 4D5307D1) in this folder: default.xex and the
data folders next to it, extracted from your disc image. Or pick another folder in the launcher (Play tab, Folder...).
No game files come with PGR3 ReGPU.
"@
# VR is in the package only when the build has OpenXR (thirdparty/openxr; CMake copies openxr_loader.dll beside pgr3.exe).
$hasXr = Test-Path (Join-Path $rel "openxr_loader.dll")
$vrText = if ($hasXr) { "VR (experimental) is on the VR tab:`nan OpenXR headset through a runtime with Vulkan support, such as Virtual Desktop's or SteamVR's." } else { "VR needs a build with OpenXR and is not in this package." }
$xrLicence = if ($hasXr) { ", OpenXR loader" } else { "" }
Set-Content -Encoding ascii "$pkg\README.txt" @"
PGR3 ReGPU $Version (beta) - Project Gotham Racing 3 on Windows, as a native PC program
=====================================================================================

A static recompilation of the Xbox 360 game for Windows x64 (ReXenon + the Vulkan ReGPU). Source:
https://github.com/braaap-stututu/PGR3-ReGPU-recomp

No game data is included: you need your own copy of Project Gotham Racing 3 (Europe disc, title 4D5307D1).

Start
-----
1. Extract the disc's files into the game folder here (see game\PUT THE GAME HERE.txt), or pick their folder in the
   launcher.
2. Run PGR3Launcher.exe and press Play. The first start compiles the game's shaders (about a minute or more).

Portable: nothing is installed. Saves, settings, shader caches and logs stay in the user folder created here
(portable.txt). Move or copy the whole folder and it comes along; delete the folder to remove everything.

Needs: Windows 10 or 11 (64-bit) with the Microsoft Edge WebView2 runtime (part of Windows 11) for the launcher, and a
graphics card with an up-to-date Vulkan driver. pgr3.exe also runs without the launcher (it reads user\settings.ini).

Controls: an Xbox controller, or the keyboard as player 1 (Enter = A, Backspace = B, Escape = Start, arrows = d-pad,
W/S throttle/brake, A/D steer). F4 or holding BACK + START opens the quit box.

Beta: boot, menus, car purchase and races run with sound; the London race matches the console. Expect bugs. Triple
screens and telemetry are on the launcher's tabs; $vrText

Licences: PGR3 ReGPU is MIT-licensed (LICENSE). Third-party parts: NOTICE.md, NOTICE-wheel.md and the licenses folder (FFmpeg LGPL, FidelityFX, DXC, ReGPU, ReXenon,
meshoptimizer, SMAA, CMAA 2, Vulkan Memory Allocator, volk, SDL3$xrLicence).
"@
Copy-Item (Join-Path $root "LICENSE"), (Join-Path $root "NOTICE.md"), (Join-Path $root "NOTICE-wheel.md") $pkg
$licences = [ordered]@{
  "ffmpeg-LICENSE.txt"            = "thirdparty\ffmpeg\LICENSE.txt"
  "fidelityfx-license.md"         = "thirdparty\fidelityfx\Kits\FidelityFX\docs\license.md"
  "dxc-LICENSE-LLVM.txt"          = "thirdparty\dxc\LICENSE-LLVM.txt"
  "dxc-LICENSE-MIT.txt"           = "thirdparty\dxc\LICENCE-MIT.txt"
  "dxc-LICENSE-MS.txt"            = "thirdparty\dxc\LICENSE-MS.txt"
  "ReGPU-LICENSE.txt"             = "thirdparty\ReGPU-vk\LICENSE"
  "vma-LICENSE.txt"               = "thirdparty\ReGPU-vk\thirdparty\vma\LICENSE.txt"
  "volk-LICENSE.md"               = "thirdparty\ReGPU-vk\thirdparty\volk\LICENSE.md"
  "Vulkan-Headers-LICENSE.md"     = "thirdparty\ReGPU-vk\thirdparty\Vulkan-Headers\LICENSE.md"
  "ReXenon-LICENSE.md"            = "thirdparty\ReXenon\LICENSE.md"
  "meshoptimizer-LICENSE.md"      = "thirdparty\meshoptimizer\LICENSE.md"
  "smaa-LICENSE.txt"              = "thirdparty\aa\smaa\LICENSE.txt"
  "cmaa2-license.txt"             = "thirdparty\aa\cmaa2\license.txt"
  "SDL3-LICENSE.txt"              = "thirdparty\sdl3\licenses\SDL3\LICENSE.txt"
}
foreach ($k in $licences.Keys) {
  $src = Join-Path $root $licences[$k]
  if (-not (Test-Path $src)) { throw "licence file missing: $($licences[$k])" }
  Copy-Item $src (Join-Path "$pkg\licenses" $k)
}
if (Test-Path "$pkg\openxr_loader.dll") {
  $xr = Join-Path $root "thirdparty\openxr\LICENSE"
  if (Test-Path $xr) { Copy-Item $xr "$pkg\licenses\openxr-LICENSE.txt" } else { throw "openxr_loader.dll without thirdparty\openxr\LICENSE" }
}

# ---- nothing that isn't ours to ship
$bad = Get-ChildItem $pkg -Recurse -File | Where-Object { $_.Extension -in ".xex", ".iso", ".bin", ".pdb" -or $_.Name -in "settings.ini", "title.png", "pgr3.ico" }
if ($bad) { throw "unexpected files in the package: $($bad.Name -join ', ')" }

Compress-Archive -Path "$pkg\*" -DestinationPath $zip -CompressionLevel Optimal
$size = (Get-Item $zip).Length / 1MB
"package: $pkg"
"zip: $zip ({0:N1} MB)" -f $size
(Get-FileHash $zip -Algorithm SHA256).Hash
