# Stages the Zelda Engine mod into build\engine: the host copied as "Zelda Engine.exe" (the name turns on mod mode,
# soh\MergeShip\Engine\ZeEngine.inc), the engines and support files from build\latest. The folder keeps its own
# settings and saves. The archives made from the user's own ROMs (oot.o2r, mm.o2r) are hard-linked, never copied
# into anything that ships.
#
#   powershell -File tools\stage_engine.ps1
param(
    [string]$Source = (Join-Path $PSScriptRoot '..\build\latest'),
    [string]$Dest = (Join-Path $PSScriptRoot '..\build\engine')
)
$ErrorActionPreference = 'Stop'
$Source = (Resolve-Path $Source).Path
New-Item -ItemType Directory -Force $Dest | Out-Null
$Dest = (Resolve-Path $Dest).Path

Copy-Item (Join-Path $Source 'mergeship.exe') (Join-Path $Dest 'Zelda Engine.exe') -Force
foreach ($f in 'libultraship.dll', 'SDL2.dll', 'soh.dll', '2ship.dll', 'soh.o2r', 'mergeship2.o2r', '2ship.o2r',
               'gamecontrollerdb.txt', 'mergeship.pdb', 'soh.pdb', '2ship.pdb', 'libultraship.pdb') {
    $src = Join-Path $Source $f
    if (Test-Path $src) { Copy-Item $src (Join-Path $Dest $f) -Force }
}
foreach ($f in 'oot.o2r', 'mm.o2r') {
    $src = Join-Path $Source $f
    $dst = Join-Path $Dest $f
    if ((Test-Path $src) -and -not (Test-Path $dst)) {
        New-Item -ItemType HardLink -Path $dst -Target $src | Out-Null
    }
}
foreach ($d in 'assets') {
    $src = Join-Path $Source $d
    if ((Test-Path $src) -and -not (Test-Path (Join-Path $Dest $d))) { Copy-Item $src (Join-Path $Dest $d) -Recurse }
}
# the mod's own HUD and pause-screen art (tools\pause_art\bake.py), fresh every stage
$ui = Join-Path $Source 'zengine\ui'
if (Test-Path $ui) {
    New-Item -ItemType Directory -Force (Join-Path $Dest 'zengine') | Out-Null
    Copy-Item $ui (Join-Path $Dest 'zengine') -Recurse -Force
}
Write-Output "Staged the Zelda Engine in $Dest"
