<#
.SYNOPSIS
    Zero-DOM WebAssembly & WebGPU build & serve script for Increation.

.EXAMPLE
    .\build-web.ps1
    .\build-web.ps1 -NoServe
    .\build-web.ps1 -Clean -NoServe
    .\build-web.ps1 -Port 8080
#>

[CmdletBinding()]
param (
    [switch]$Clean,
    [switch]$NoServe,
    [switch]$NoLaunch,
    [switch]$NoRun,
    [int]$Port = 8080,
    [switch]$BootstrapEmsdk
)

$ErrorActionPreference = "Stop"

$rootDir = $PSScriptRoot
if (-not $rootDir) { $rootDir = Get-Location }
Set-Location $rootDir

Write-Host "==================================================================" -ForegroundColor Cyan
Write-Host "  Increation Zero-DOM WebAssembly & WebGPU Build" -ForegroundColor Cyan
Write-Host "==================================================================" -ForegroundColor Cyan

function Stop-ExistingWebServer {
    param([int]$TargetPort = 8080)
    try {
        $connections = Get-NetTCPConnection -LocalPort $TargetPort -ErrorAction SilentlyContinue
        if ($connections) {
            $pidsToKill = $connections | Select-Object -ExpandProperty OwningProcess -Unique | Where-Object { $_ -gt 0 -and $_ -ne $PID }
            foreach ($p in $pidsToKill) {
                Stop-Process -Id $p -Force -ErrorAction SilentlyContinue
            }
        }
    } catch {}
}

# ------------------------------------------------------------------
# STEP 1: Verify Emscripten Toolchain
# ------------------------------------------------------------------
Write-Host "`n[*] STEP 1: Verifying Emscripten (emcc) toolchain..." -ForegroundColor Yellow

$emsdkCandidatePaths = @(
    "C:\emsdk",
    "$env:USERPROFILE\emsdk",
    "C:\git\eatsbeats\emsdk",
    "C:\git\eatsbits\emsdk",
    (Join-Path (Split-Path $rootDir -Parent) "encharted\emsdk"),
    (Join-Path $rootDir "emsdk")
) + (Get-ChildItem -Path (Join-Path (Split-Path $rootDir -Parent) "*\emsdk") -Directory -ErrorAction SilentlyContinue | Select-Object -ExpandProperty FullName)

if (-not (Get-Command "emcc" -ErrorAction SilentlyContinue)) {
    $foundEmsdk = $null
    foreach ($cand in $emsdkCandidatePaths) {
        if (Test-Path $cand) {
            $foundEmsdk = $cand
            break
        }
    }

    if ($foundEmsdk) {
        Write-Host "    Found Emscripten SDK at: $foundEmsdk" -ForegroundColor Green
        $batScript = Join-Path $foundEmsdk "emsdk_env.bat"
        if (Test-Path $batScript) {
            cmd.exe /c "call `"$batScript`" > nul && set" | ForEach-Object {
                if ($_ -match '^(.*?)=(.*)$') {
                    [System.Environment]::SetEnvironmentVariable($matches[1], $matches[2], "Process")
                }
            }
        }
    } elseif ($BootstrapEmsdk) {
        $emsdkDir = Join-Path $rootDir "emsdk"
        if (-not (Test-Path $emsdkDir)) {
            git clone https://github.com/emscripten-core/emsdk.git $emsdkDir
        }
        Set-Location $emsdkDir
        .\emsdk.bat install latest
        .\emsdk.bat activate latest
        . .\emsdk_env.ps1
        Set-Location $rootDir
    } else {
        Write-Error "Emscripten compiler (emcc) was not found. Install C:\emsdk or run .\build-web.ps1 -BootstrapEmsdk"
        exit 1
    }
}

$emccVer = (emcc --version)[0]
Write-Host "    Found Emscripten: $emccVer" -ForegroundColor Green

# ------------------------------------------------------------------
# STEP 2: Configure & Build Web Target
# ------------------------------------------------------------------
$buildDir = Join-Path $rootDir "build-web"

if ($Clean -and (Test-Path $buildDir)) {
    Write-Host "`n[*] Cleaning previous web build directory ('$buildDir')..." -ForegroundColor Yellow
    Remove-Item -Recurse -Force $buildDir
}

if (-not (Test-Path $buildDir)) {
    New-Item -ItemType Directory -Path $buildDir | Out-Null
}

try {
    $ninjaDir = python -c "import ninja; print(ninja.BIN_DIR)" 2>$null
    if ($ninjaDir -and (Test-Path $ninjaDir)) {
        $env:PATH = "$ninjaDir;$env:PATH"
    }
    $userBase = python -m site --user-base 2>$null
    if ($userBase) {
        $userScripts = Join-Path $userBase "Scripts"
        if (Test-Path $userScripts) {
            $env:PATH = "$userScripts;$env:PATH"
        }
    }
} catch {}

Write-Host "`n[*] STEP 2: Configuring CMake with Emscripten..." -ForegroundColor Yellow
emcmake cmake -B build-web -S . -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
if ($LASTEXITCODE -ne 0) {
    Write-Error "CMake configuration failed."
    exit $LASTEXITCODE
}

Write-Host "`n[*] STEP 3: Compiling increation (Zero-DOM WASM + WebGPU)..." -ForegroundColor Yellow
cmake --build build-web --target increation --config Release --parallel
if ($LASTEXITCODE -ne 0) {
    Write-Error "Compilation failed."
    exit $LASTEXITCODE
}

if (Test-Path (Join-Path $buildDir "increation.html")) {
    Copy-Item (Join-Path $buildDir "increation.html") -Destination (Join-Path $buildDir "index.html") -Force
}

Write-Host "`n[+] Web build successful!" -ForegroundColor Green

# ------------------------------------------------------------------
# Payload & Binary Size Analysis (Raw vs Gzip Wire Transfer)
# ------------------------------------------------------------------
$webArtifacts = @(
    @{ Name = "increation.wasm"; Desc = "WASM 2.5D Earth-History & Encharted Engine" },
    @{ Name = "increation.data"; Desc = "Preloaded Global DEM/Climate/Rivers & Chronicle" },
    @{ Name = "increation.js";   Desc = "Emscripten & emdawnwebgpu Runtime Bridge" },
    @{ Name = "index.html";      Desc = "Zero-DOM Full-Canvas WebGPU Host" }
)

$totalRaw = 0
$totalWire = 0
Write-Host ("`n  {0,-18} {1,12} {2,14} {3,10}   {4}" -f "Artifact", "Raw Size", "Wire (Gzip)", "Savings", "Description") -ForegroundColor Yellow
Write-Host "  --------------------------------------------------------------------------------------" -ForegroundColor Gray

foreach ($item in $webArtifacts) {
    $p = Join-Path $buildDir $item.Name
    if (Test-Path $p) {
        $rawBytes = (Get-Item $p).Length
        $totalRaw += $rawBytes
        $rawBuffer = [System.IO.File]::ReadAllBytes($p)
        $ms = New-Object System.IO.MemoryStream
        $gz = New-Object System.IO.Compression.GZipStream($ms, [System.IO.Compression.CompressionMode]::Compress)
        $gz.Write($rawBuffer, 0, $rawBuffer.Length)
        $gz.Close()
        $wireBytes = $ms.ToArray().Length
        $ms.Close()
        $totalWire += $wireBytes

        $savedPct = if ($rawBytes -gt 0) { [math]::Round((1.0 - ($wireBytes / $rawBytes)) * 100.0, 1) } else { 0.0 }
        $rawStr = if ($rawBytes -ge 1MB) { "{0:N2} MB" -f ($rawBytes / 1MB) } else { "{0:N1} KB" -f ($rawBytes / 1KB) }
        $wireStr = if ($wireBytes -ge 1MB) { "{0:N2} MB" -f ($wireBytes / 1MB) } else { "{0:N1} KB" -f ($wireBytes / 1KB) }
        Write-Host ("  {0,-18} {1,12} {2,14} {3,10}   {4}" -f $item.Name, $rawStr, $wireStr, ("-{0:N1}%" -f $savedPct), $item.Desc) -ForegroundColor White
    }
}

$totRawStr = if ($totalRaw -ge 1MB) { "{0:N2} MB" -f ($totalRaw / 1MB) } else { "{0:N1} KB" -f ($totalRaw / 1KB) }
$totWireStr = if ($totalWire -ge 1MB) { "{0:N2} MB" -f ($totalWire / 1MB) } else { "{0:N1} KB" -f ($totalWire / 1KB) }
$totSaved = if ($totalRaw -gt 0) { [math]::Round((1.0 - ($totalWire / $totalRaw)) * 100.0, 1) } else { 0.0 }
Write-Host "  --------------------------------------------------------------------------------------" -ForegroundColor Gray
Write-Host ("  {0,-18} {1,12} {2,14} {3,10}   {4}`n" -f "TOTAL PAYLOAD", $totRawStr, $totWireStr, ("-{0:N1}%" -f $totSaved), "CDN Wire Footprint") -ForegroundColor Green

# ------------------------------------------------------------------
# STEP 4: Local HTTP Server & Browser Launch
# ------------------------------------------------------------------
if (-not ($NoServe -or $NoLaunch -or $NoRun)) {
    Stop-ExistingWebServer -TargetPort $Port
    $url = "http://localhost:$Port/index.html"
    Write-Host "[*] STEP 4: Starting local HTTP server on port $Port..." -ForegroundColor Yellow
    Write-Host "    [+] Opening browser: $url" -ForegroundColor Green

    $serverScript = @"
import os, http.server, socketserver

web_dir = r'$buildDir'
if os.path.exists(web_dir):
    os.chdir(web_dir)

class CustomHandler(http.server.SimpleHTTPRequestHandler):
    def end_headers(self):
        self.send_header('Cross-Origin-Opener-Policy', 'same-origin')
        self.send_header('Cross-Origin-Embedder-Policy', 'require-corp')
        super().end_headers()

socketserver.TCPServer.allow_reuse_address = True
with socketserver.TCPServer(('', $Port), CustomHandler) as httpd:
    print('Serving HTTP on 0.0.0.0 port $Port with COOP/COEP headers...', flush=True)
    httpd.serve_forever()
"@

    $serverScriptPath = Join-Path $buildDir "serve.py"
    Set-Content -Path $serverScriptPath -Value $serverScript
    Start-Process $url
    python $serverScriptPath
} else {
    Write-Host "[*] Build completed. Server & browser launch skipped." -ForegroundColor Gray
}
