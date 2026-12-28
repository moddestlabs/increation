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
Write-Host "  Increation 2.5D Living Cartography Earth-History Engine (Native Build)" -ForegroundColor Cyan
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
    @{ Path = $exePath;                                                      Label = "increation.exe";                  Desc = "Native 2.5D Earth-History & Encharted Binary" },
    @{ Path = (Join-Path $exeDir "wgpu_native.dll");                         Label = "wgpu_native.dll";                 Desc = "WebGPU Native Graphics Runtime" },
    @{ Path = (Join-Path $PSScriptRoot "scenes\biblical_world.eats");        Label = "scenes/biblical_world.eats";      Desc = "Full Earth Eatscript Entry Scene" },
    @{ Path = (Join-Path $PSScriptRoot "data\earth_global.dem16");           Label = "data/earth_global.dem16";         Desc = "Global 16-bit Elevation & Bathymetry DEM" },
    @{ Path = (Join-Path $PSScriptRoot "data\earth_global.clim");            Label = "data/earth_global.clim";          Desc = "Global Temperature & Moisture Climate Grid" },
    @{ Path = (Join-Path $PSScriptRoot "data\earth_global.rivers");          Label = "data/earth_global.rivers";        Desc = "Natural Earth 1:50m Major River Polylines" },
    @{ Path = (Join-Path $PSScriptRoot "data\biblical_world_chronicle.json"); Label = "data/biblical_world_chronicle.json"; Desc = "Event-Sourced Biblical & Worldwide Chronicle" }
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
