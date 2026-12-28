<#
.SYNOPSIS
    Build script for Increation (2.5D Living Cartography Earth-History Engine).
#>

[CmdletBinding()]
param (
    [switch]$Clean,
    [ValidateSet("Release", "Debug", "RelWithDebInfo")]
    [string]$Config = "Release",
    [switch]$NoLaunch,
    [switch]$NoRun
)

$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

Write-Host "==============================================================================" -ForegroundColor Cyan
Write-Host "  Increation 2.5D Living Cartography Earth-History Engine Build Script" -ForegroundColor Cyan
Write-Host "==============================================================================" -ForegroundColor Cyan

if ($Clean -and (Test-Path "build")) {
    Write-Host "[Increation] Cleaning build directory..." -ForegroundColor Yellow
    Remove-Item -Recurse -Force "build"
}

cmake -B build -S . -DBUILD_TESTING=OFF
if ($LASTEXITCODE -ne 0) { throw "CMake configuration failed." }

cmake --build build --config $Config --target increation --parallel
if ($LASTEXITCODE -ne 0) { throw "CMake build failed." }

$exeDir = Join-Path $PSScriptRoot "build\$Config"
if (-not (Test-Path (Join-Path $exeDir "increation.exe"))) {
    $exeDir = Join-Path $PSScriptRoot "build"
}
$exePath = Join-Path $exeDir "increation.exe"

Write-Host "[Increation] Built successfully: $exePath" -ForegroundColor Green

if ($NoRun -or $NoLaunch) {
    Write-Host "[Increation] -NoRun / -NoLaunch specified; skipping execution." -ForegroundColor Gray
    exit 0
}

& $exePath
