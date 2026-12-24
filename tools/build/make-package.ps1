# Assemble the portable release: one folder, and one zip of it, that RecompLauncher (or a player by hand) unpacks
# and runs. Nothing in it comes from the game: the player's PC builds the game from their own .nup on first run.
#
#   pwsh tools\build\make-package.ps1                       -> xc3\build\package\Aionios-Native-v<ver>-Windows-x64[.zip]
#
# Inputs, each built beforehand (docs/BUILD.md):
#   launcher\src-tauri\target\release\Aionios.exe           tools\build\build-launcher.ps1
#   xc3\build\release\dll\xc3_rt.dll + .lib + .map          tools\build\build-release.ps1
#   xc3\build\release\tools\python                          tools\build\build-release.ps1 (without -SkipPython)
#   third_party\fefw-recomp\tools\shaders\build\publish\win-x64   tools\build\build-release.ps1 (without -SkipHarness)
#   spirv-val (Vulkan SDK)
#
# Layout of the release (RecompLauncher reads recomplauncher.json at the top, next to the program):
#   Aionios.exe  recomplauncher.json  README.txt
#   engine\      xc3_setup.py, shader\*.py, src\ (stub), include\ (nxrecomp ABI headers), sites\
#   runtime\     xc3_rt.dll .lib .map
#   tools\       python\  spirv_harness\  spirv-val\      (Zig is not shipped: the setup engine downloads it)
#   licenses\
param(
    [string]$Out = '',
    [string]$Launcher = '',
    [string]$RuntimeDir = '',
    [string]$PythonDir = '',
    [string]$HarnessDir = '',
    [string]$SpirvVal = '',
    [switch]$NoZip
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)

function Need([string]$path, [string]$what) {
    if (-not $path -or -not (Test-Path -LiteralPath $path)) { throw "missing: $what ($path)" }
}
function Size([string]$p) { ((Get-ChildItem -LiteralPath $p -Recurse -File | Measure-Object Length -Sum).Sum / 1MB) }
function CopyTree([string]$from, [string]$to) {
    New-Item -ItemType Directory -Force $to | Out-Null
    robocopy $from $to /MIR /NFL /NDL /NJH /NJS /NP /XD __pycache__ | Out-Null
    if ($LASTEXITCODE -ge 8) { throw "robocopy $from -> $to failed ($LASTEXITCODE)" }
    $global:LASTEXITCODE = 0
}

# ---- inputs --------------------------------------------------------------------------------------------------
$cargo = Get-Content (Join-Path $repo 'launcher\src-tauri\Cargo.toml') -Raw
$version = [regex]::Match($cargo, '(?m)^version\s*=\s*"([^"]+)"').Groups[1].Value
if (-not $version) { throw 'no version in launcher\src-tauri\Cargo.toml' }
if (-not $Launcher) { $Launcher = Join-Path $repo 'launcher\src-tauri\target\release\Aionios.exe' }
if (-not $RuntimeDir) { $RuntimeDir = Join-Path $repo 'xc3\build\release\dll' }
if (-not $PythonDir) { $PythonDir = Join-Path $repo 'xc3\build\release\tools\python' }
if (-not $HarnessDir) { $HarnessDir = Join-Path $repo 'third_party\fefw-recomp\tools\shaders\build\publish\win-x64' }
if (-not $SpirvVal) {
    $cands = @()
    if ($env:VULKAN_SDK) { $cands += Join-Path $env:VULKAN_SDK 'Bin\spirv-val.exe' }
    $cands += Get-ChildItem 'C:\VulkanSDK' -Directory -ErrorAction SilentlyContinue | Sort-Object Name -Descending |
              ForEach-Object { Join-Path $_.FullName 'Bin\spirv-val.exe' }
    $SpirvVal = $cands | Where-Object { Test-Path $_ } | Select-Object -First 1
}
Need $Launcher 'Aionios.exe (tools\build\build-launcher.ps1)'
Need (Join-Path $RuntimeDir 'xc3_rt.dll') 'xc3_rt.dll (tools\build\build-release.ps1)'
Need (Join-Path $RuntimeDir 'xc3_rt.lib') 'xc3_rt.lib (tools\build\build-release.ps1)'
Need (Join-Path $PythonDir 'python.exe') 'the embeddable Python (tools\build\build-release.ps1 without -SkipPython)'
Need (Join-Path $HarnessDir 'spirv_harness.exe') 'the published shader harness (tools\build\build-release.ps1 without -SkipHarness)'
Need $SpirvVal 'spirv-val.exe (the Vulkan SDK)'
$include = Join-Path $repo 'third_party\fefw-recomp\recomp\include'
Need (Join-Path $include 'nxrecomp\cxx.h') 'the nxrecomp ABI headers (third_party\fefw-recomp\recomp\include)'

if (-not $Out) { $Out = Join-Path $repo 'xc3\build\package' }
$name = "Aionios-Native-v$version-Windows-x64"
$dst = Join-Path $Out $name
if (Test-Path $dst) { Remove-Item $dst -Recurse -Force }
New-Item -ItemType Directory -Force $dst | Out-Null
Write-Host "package: $dst"

# ---- the program and its manifest ----------------------------------------------------------------------------
Copy-Item $Launcher (Join-Path $dst 'Aionios.exe')
# The manifest's settings come from launcher/settings.json, as the launcher's own panel does: never ship a stale one.
& (Join-Path $PythonDir 'python.exe') (Join-Path $repo 'tools\build\gen_launcher_manifest.py') --check
if ($LASTEXITCODE -ne 0) { throw 'recomplauncher.json is out of date: run tools\build\build-launcher.ps1' }
Copy-Item (Join-Path $repo 'recomplauncher.json') $dst
Copy-Item (Join-Path $repo 'tools\build\PACKAGE-README.txt') (Join-Path $dst 'README.txt')
Set-Content -Path (Join-Path $dst 'version.txt') -Value $version -Encoding ascii   # read by the engine's bug report

# ---- engine ----------------------------------------------------------------------------------------------------
$eng = Join-Path $dst 'engine'
New-Item -ItemType Directory -Force $eng, (Join-Path $eng 'shader'), (Join-Path $eng 'src'), (Join-Path $eng 'sites') | Out-Null
foreach ($script in 'xc3_setup.py', 'ffmpeg_cache.py', 'pipeline_seed.py', 'pipelines.seed') { Copy-Item (Join-Path $repo "tools\setup\$script") $eng }
# The mods' code patches (stage_patch), and their Switch 1 models (convert_mods).
foreach ($f in 'exefs_patch.py', 'model_convert.py', 'arh_index.py') { Copy-Item (Join-Path $repo "tools\mods\$f") $eng }
foreach ($f in 'ard_index.py', 'extract_embedded.py', 'xbc1_codec.py', 'build_cache.py', 'pack.py') {
    Copy-Item (Join-Path $repo "tools\shader\cache\$f") (Join-Path $eng 'shader')
}
foreach ($f in 'xc3_stub.cpp', 'xc3_boot.res', 'xc3_modules.h', 'xc3_query.h', 'xc3_vector.h', 'xc3_occlusion.h') { Copy-Item (Join-Path $repo "xc3\src\$f") (Join-Path $eng 'src') }
Get-ChildItem (Join-Path $repo 'xc3\sites') -Filter 'sites-*.txt' | Copy-Item -Destination (Join-Path $eng 'sites')
CopyTree $include (Join-Path $eng 'include')

# ---- runtime ---------------------------------------------------------------------------------------------------
$rt = Join-Path $dst 'runtime'
New-Item -ItemType Directory -Force $rt | Out-Null
foreach ($f in 'xc3_rt.dll', 'xc3_rt.lib', 'xc3_rt.map') {
    $p = Join-Path $RuntimeDir $f
    if (Test-Path $p) { Copy-Item $p $rt }
}
# HD Rumble: the setup engine copies every DLL of runtime\ beside the game's exe, where the runtime looks for this one.
& (Join-Path $PSScriptRoot 'fetch-renhdrum.ps1') -OutDir $rt

# ---- tools -----------------------------------------------------------------------------------------------------
CopyTree $PythonDir (Join-Path $dst 'tools\python')
# The lifter reads the game's config from <site-packages>\games\xc3ns2 (nxrecomp/config.py: load_game).
$games = Join-Path $dst 'tools\python\Lib\site-packages\games\xc3ns2'
# Only this game's profile: the nxrecomp download also carries other games' (xc2ns2, mpr).
Get-ChildItem (Split-Path -Parent $games) -Directory -ErrorAction SilentlyContinue | Where-Object Name -ne 'xc3ns2' |
    Remove-Item -Recurse -Force
New-Item -ItemType Directory -Force $games | Out-Null
Copy-Item (Join-Path $repo 'xc3\recomp\xc3ns2\config.py') $games
Need (Join-Path $dst 'tools\python\Lib\site-packages\nxrecomp\__main__.py') 'nxrecomp inside the embedded Python'
CopyTree $HarnessDir (Join-Path $dst 'tools\spirv_harness')
New-Item -ItemType Directory -Force (Join-Path $dst 'tools\spirv-val') | Out-Null
Copy-Item $SpirvVal (Join-Path $dst 'tools\spirv-val\spirv-val.exe')

# ---- licences --------------------------------------------------------------------------------------------------
$lic = Join-Path $dst 'licenses'
New-Item -ItemType Directory -Force $lic | Out-Null
foreach ($f in 'LICENSE', 'THIRD_PARTY_NOTICES.md') { Copy-Item (Join-Path $repo $f) $lic }
Get-ChildItem (Join-Path $repo 'licenses') -File | Copy-Item -Destination $lic
$rhLic = Join-Path $lic 'renhdrum'
New-Item -ItemType Directory -Force $rhLic | Out-Null
foreach ($f in 'LICENSE-MIT', 'LICENSE-APACHE', 'NOTICE') {
    Copy-Item (Join-Path $repo "third_party\fefw-recomp\runtime\third_party\renhdrum\$f") $rhLic
}
$apache = Join-Path $repo 'licenses\Apache-2.0.txt'
$head = @'
spirv-val.exe - part of SPIRV-Tools, https://github.com/KhronosGroup/SPIRV-Tools
Copyright (c) The Khronos Group Inc. Licensed under the Apache License, Version 2.0.
An unmodified copy of the binary from the Vulkan SDK (LunarG), shipped so the shader translator can validate its
output on a PC without the Vulkan SDK. The full licence text follows.

--------------------------------------------------------------------------------

'@
Set-Content -LiteralPath (Join-Path $dst 'tools\spirv-val\LICENSE.txt') -Value $head -Encoding utf8NoBOM
if (Test-Path $apache) { Add-Content -LiteralPath (Join-Path $dst 'tools\spirv-val\LICENSE.txt') -Value (Get-Content $apache -Raw) }
$zigVer = [regex]::Match((Get-Content -LiteralPath (Join-Path $repo 'tools\setup\xc3_setup.py') -Raw), '(?m)^ZIG_VERSION = "([^"]+)"').Groups[1].Value
if (-not $zigVer) { throw 'no ZIG_VERSION in tools\setup\xc3_setup.py' }
$rhVer = ((Get-Content -LiteralPath (Join-Path $repo 'tools\setup\deps.lock.json') -Raw | ConvertFrom-Json).sources | Where-Object { $_.name -eq 'renhdrum' }).version
$pyVer = (& (Join-Path $PythonDir 'python.exe') -c "import sys; print('%d.%d.%d' % sys.version_info[:3])").Trim()
@"
Aionios Native - bundled tools and their licences
==================================================

  Aionios.exe            the launcher, this project (GPL-3.0-or-later); Tauri (MIT/Apache-2.0)
  engine\                the setup engine and shader tools, this project (GPL-3.0-or-later)
  engine\include         nxrecomp's ABI headers (GPL-3.0)
  runtime\xc3_rt.dll     this project and the fefw-recomp runtime (GPL-3.0-or-later); its third-party parts are
                         listed in THIRD_PARTY_NOTICES.md
  runtime\renhdrum.dll   RenHDrum $rhVer by Three-Dola (MIT OR Apache-2.0): HD Rumble on real controllers,
                         https://github.com/trzz1214/RenHDrum; licences in licenses\renhdrum
  tools\python           Python $pyVer (PSF) with capstone (BSD-3), lz4 (BSD-3), zstandard (BSD-3), nxrecomp (GPL-3.0)
  Zig $zigVer             not in this package: the setup downloads the official archive from ziglang.org into
                         recompdata\cache\tools (MIT; its clang, lld and libc++ are Apache-2.0 WITH LLVM-exception)
  tools\spirv_harness    Ryujinx's shader translator (MIT) in a self-contained .NET runtime (MIT)
  tools\spirv-val        SPIRV-Tools (Apache-2.0), see tools\spirv-val\LICENSE.txt

No code, picture, sound or text of the game is in this package. The game is built on your PC from your own copy.
engine\pipelines.seed lists which of its shaders are drawn together, as hashes and drawing settings only.
"@ | Set-Content -LiteralPath (Join-Path $lic 'BUNDLED_TOOLS.txt') -Encoding utf8NoBOM

Write-Host ("package: {0:N0} MB in {1}" -f (Size $dst), $dst)

# ---- nothing of the builder's own ------------------------------------------------------------------------------
# Compilers record source and build folders in binaries; refuse a package that would publish the builder's user name,
# profile folder, checkout path or e-mail.
& (Join-Path $PythonDir 'python.exe') (Join-Path $repo 'tools\build\check_package_private.py') $dst
if ($LASTEXITCODE -ne 0) { throw 'the package carries private details (see above); rebuild the listed files' }

# ---- zip ------------------------------------------------------------------------------------------------------
if (-not $NoZip) {
    $zip = Join-Path $Out "$name.zip"
    if (Test-Path $zip) { Remove-Item $zip -Force }
    # bsdtar (Windows' tar.exe) writes a zip far faster than Compress-Archive. The folder itself is the top entry; the
    # launcher unwraps a single wrapper folder, so recomplauncher.json still sits next to Aionios.exe.
    Push-Location $Out
    try { & tar.exe -a -c -f $zip $name } finally { Pop-Location }
    if ($LASTEXITCODE -ne 0) { throw "zip failed ($LASTEXITCODE)" }
    $hash = (Get-FileHash $zip -Algorithm SHA256).Hash.ToLower()
    # LF, not CRLF: sha256sum -c takes the CR as part of the file name.
    Set-Content -LiteralPath "$zip.sha256" -Value "$hash  $name.zip`n" -NoNewline -Encoding ascii
    Write-Host ("zip: {0:N0} MB  {1}" -f ((Get-Item $zip).Length / 1MB), $zip)
}
