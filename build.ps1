<#
.SYNOPSIS
    Native build script for Increation (2.5D Living Cartography Earth-History Engine).

.EXAMPLE
    .\build.ps1
    .\build.ps1 -Clean
    .\build.ps1 -NoRun -NoLaunch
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
Write-Host "  Increation v2 — True-Scale Interactive Historical Map & Video Engine" -ForegroundColor Cyan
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

Write-Host "`n[+] Built successfully: $exePath" -ForegroundColor Green

# ------------------------------------------------------------------
# Native Binary & Required Runtime Asset Footprint
# ------------------------------------------------------------------
function Format-ByteSize([long]$Bytes) {
    if ($Bytes -ge 1MB) { return "{0:N2} MB" -f ($Bytes / 1MB) }
    return "{0:N1} KB" -f ($Bytes / 1KB)
}

$runtimeItems = @(
    @{ Path = $exePath;                                                      Label = "increation.exe";                          Desc = "Native True-Scale WebGPU Map & Video Binary" },
    @{ Path = (Join-Path $exeDir "wgpu_native.dll");                         Label = "wgpu_native.dll";                         Desc = "WebGPU Native Graphics Runtime" },
    @{ Path = (Join-Path $PSScriptRoot "data\biblical_world_chronicle.json"); Label = "data/biblical_world_chronicle.json";      Desc = "Event-Sourced Biblical & Worldwide Chronicle" },
    @{ Path = (Join-Path $PSScriptRoot "data\regions\ancient_near_east\height_fine.f32"); Label = "data/regions/ancient_near_east"; Desc = "Macro Ancient Near East DEM + Imagery Pack" },
    @{ Path = (Join-Path $PSScriptRoot "data\regions\galilee_inset\height_fine.f32");     Label = "data/regions/galilee_inset";     Desc = "High-Res Sea of Galilee Nested Inset" }
)

Write-Host ("`n  {0,-36} {1,12}   {2}" -f "Runtime File", "Size", "Description") -ForegroundColor Yellow
Write-Host "  ----------------------------------------------------------------------------------------" -ForegroundColor Gray

[long]$totalBytes = 0
foreach ($item in $runtimeItems) {
    if (Test-Path $item.Path) {
        $len = (Get-Item $item.Path).Length
        $totalBytes += $len
        Write-Host ("  {0,-36} {1,12}   {2}" -f $item.Label, (Format-ByteSize $len), $item.Desc) -ForegroundColor White
    }
}

Write-Host "  ----------------------------------------------------------------------------------------" -ForegroundColor Gray
Write-Host ("  {0,-36} {1,12}   {2}`n" -f "TOTAL NATIVE RUNTIME FOOTPRINT", (Format-ByteSize $totalBytes), "Binary + Required Data Assets") -ForegroundColor Green

if ($NoRun -or $NoLaunch) {
    Write-Host "[Increation] -NoRun / -NoLaunch specified; skipping execution." -ForegroundColor Gray
    exit 0
}

Write-Host "[Increation] Launching native application..." -ForegroundColor Cyan
& $exePath
