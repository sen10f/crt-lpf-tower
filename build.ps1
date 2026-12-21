$ErrorActionPreference = 'Stop'

$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$BuildDir = Join-Path $Root 'build'
New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null

$Gxx = 'C:\TDM-GCC-64\bin\g++.exe'
$SdlInc = 'C:\msys64\mingw64\include\SDL2'
$SdlImportLib = 'C:\msys64\mingw64\lib\libSDL2.dll.a'
$SdlDll = 'C:\msys64\mingw64\bin\SDL2.dll'

$OutExe = Join-Path $BuildDir 'lpf-tower.exe'
$Src = Join-Path $Root 'src\main.cpp'

Write-Host "Building $OutExe ..."
& $Gxx -std=c++17 -O2 -Wall -Wextra -I"$SdlInc" "$Src" "$SdlImportLib" -lm -o "$OutExe"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Copy-Item -Force "$SdlDll" "$BuildDir\SDL2.dll"
Write-Host "Build OK: $OutExe"
