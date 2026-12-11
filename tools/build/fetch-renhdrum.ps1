# SPDX-License-Identifier: GPL-3.0-or-later
# Put renhdrum.dll (RenHDrum, MIT OR Apache-2.0: HD Rumble on real controllers) into a folder.
#
#   pwsh tools\build\fetch-renhdrum.ps1 -OutDir xc3\build\release
#
# The file and its SHA-256 are the "renhdrum" entry of tools\setup\deps.lock.json. It is downloaded once into
# xc3\build\deps (git-ignored) and checked against the hash on every call; a file with another hash is never copied.
# The runtime loads it from beside the exe and works without it (plain two-motor rumble).
param([Parameter(Mandatory = $true)][string]$OutDir)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$lock = Get-Content -LiteralPath (Join-Path $repo 'tools\setup\deps.lock.json') -Raw | ConvertFrom-Json
$dep = $lock.sources | Where-Object { $_.name -eq 'renhdrum' }
if (-not $dep) { throw 'no "renhdrum" entry in tools\setup\deps.lock.json' }

$cacheDir = Join-Path $repo ('xc3\build\deps\renhdrum-' + $dep.version)
$cached = Join-Path $cacheDir 'renhdrum.dll'
function Sha([string]$p) { (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLowerInvariant() }

if (-not (Test-Path -LiteralPath $cached) -or (Sha $cached) -ne $dep.sha256) {
    New-Item -ItemType Directory -Force $cacheDir | Out-Null
    $tmp = "$cached.part"
    Invoke-WebRequest -Uri $dep.url -OutFile $tmp -UserAgent 'fetch-renhdrum'
    $got = Sha $tmp
    if ($got -ne $dep.sha256) {
        Remove-Item -LiteralPath $tmp -Force
        throw "renhdrum.dll: SHA-256 $got, expected $($dep.sha256) ($($dep.url))"
    }
    Move-Item -LiteralPath $tmp -Destination $cached -Force
}
New-Item -ItemType Directory -Force $OutDir | Out-Null
Copy-Item -LiteralPath $cached -Destination (Join-Path $OutDir 'renhdrum.dll') -Force
Write-Host ("renhdrum.dll {0} -> {1}" -f $dep.version, $OutDir)
