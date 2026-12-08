# SPDX-License-Identifier: GPL-3.0-or-later
# Build Aionios.exe (launcher\) for a release.
#
#   pwsh tools\build\build-launcher.ps1
#
# Use this, not a bare `cargo build`: only `tauri build` embeds the page into the exe (a plain cargo build makes a
# development exe that tries to load http://localhost and shows "can't reach this page"). It also strips the
# builder's folders (the cargo registry under the user profile, the checkout) from the exe's panic messages.
# Needs Node, the MSVC Rust toolchain and the Visual Studio build tools; set XC2_ENV to a script that puts them on PATH.
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$launcher = Join-Path $repo 'launcher'
if ($env:XC2_ENV) { if (-not (Test-Path $env:XC2_ENV)) { throw "XC2_ENV points at a file that does not exist: $env:XC2_ENV" }; . $env:XC2_ENV | Out-Null }
if (-not $env:RUSTUP_TOOLCHAIN) { $env:RUSTUP_TOOLCHAIN = 'stable-x86_64-pc-windows-msvc' }

# CARGO_ENCODED_RUSTFLAGS separates flags with 0x1f, so folders with spaces survive (RUSTFLAGS splits on spaces).
$cargoHome = if ($env:CARGO_HOME) { $env:CARGO_HOME } else { Join-Path $env:USERPROFILE '.cargo' }
$rustupHome = if ($env:RUSTUP_HOME) { $env:RUSTUP_HOME } else { Join-Path $env:USERPROFILE '.rustup' }
$flags = @(
    "--remap-path-prefix=$cargoHome=cargo",
    "--remap-path-prefix=$rustupHome=rustup",
    "--remap-path-prefix=$repo=aionios",
    "--remap-path-prefix=$env:USERPROFILE=home"
)
$env:CARGO_ENCODED_RUSTFLAGS = $flags -join [char]0x1f

# recomplauncher.json carries the same settings as the page (launcher/settings.json): bring it up to date first.
$pyExe = if ($env:XC2_PYTHON) { $env:XC2_PYTHON } else { 'python' }
& $pyExe (Join-Path $PSScriptRoot 'gen_launcher_manifest.py')
if ($LASTEXITCODE -ne 0) { throw 'recomplauncher.json could not be generated' }

Push-Location $launcher
try {
    if (-not (Test-Path (Join-Path $launcher 'node_modules'))) {
        & npm ci
        if ($LASTEXITCODE -ne 0) { throw 'npm ci failed' }
    }
    & npm run tauri build -- --no-bundle
    if ($LASTEXITCODE -ne 0) { throw 'the launcher did not build' }
} finally {
    Pop-Location
    Remove-Item Env:CARGO_ENCODED_RUSTFLAGS -ErrorAction SilentlyContinue
}
$exe = Join-Path $launcher 'src-tauri\target\release\Aionios.exe'
Write-Host ("Aionios.exe: {0:N1} MB -> {1}" -f ((Get-Item $exe).Length / 1MB), $exe)
