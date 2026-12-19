# Package Deltagram.exe + pinned prebuilt chatmail/core v2.69.0 into a portable Windows x64 ZIP.
param(
    [string]$BuildDir = ""
)

$ErrorActionPreference = "Stop"

$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
if ([string]::IsNullOrWhiteSpace($BuildDir)) {
    $BuildDir = Join-Path $Root "tdesktop\out\Release"
}

$Version = (Get-Content (Join-Path $Root ".version") -Raw).Trim()

# Parse pinned Core constants from nix/context-sources.sh
$CoreVars = @{}
foreach ($line in Get-Content (Join-Path $Root "nix\context-sources.sh")) {
    if ($line -match '^\s*([A-Z0-9_]+)=(.+)\s*$') {
        $CoreVars[$Matches[1]] = $Matches[2].Trim()
    }
}
$CoreVersion = $CoreVars["CORE_VERSION"]
$CoreUrl = $CoreVars["CORE_RPC_WIN64_URL"]
$CoreSha = $CoreVars["CORE_RPC_WIN64_SHA256"].ToLowerInvariant()

$DistDir = Join-Path $Root "dist"
$PrebuiltDir = Join-Path $Root "data\prebuilt-core"
New-Item -ItemType Directory -Force -Path $DistDir, $PrebuiltDir | Out-Null

# Locate built Telegram.exe
$ExeCandidates = @(
    (Join-Path $BuildDir "Telegram.exe"),
    (Join-Path $BuildDir "Release\Telegram.exe"),
    (Join-Path $BuildDir "bin\Telegram.exe")
)
$ExeSrc = $null
foreach ($c in $ExeCandidates) {
    if (Test-Path $c) {
        $ExeSrc = $c
        break
    }
}
if (-not $ExeSrc) {
    throw "Missing built Telegram.exe in $BuildDir"
}
$ExeDir = Split-Path -Parent $ExeSrc

# 1. Fetch & verify pinned prebuilt chatmail/core Windows x64 RPC server
$CoreBin = Join-Path $PrebuiltDir "deltachat-rpc-server-$CoreVersion-win64.exe"
$NeedDownload = $true
if (Test-Path $CoreBin) {
    $actual = (Get-FileHash -Path $CoreBin -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($actual -eq $CoreSha) {
        $NeedDownload = $false
        Write-Host "Using cached prebuilt chatmail/core $CoreVersion (win64)"
    }
}
if ($NeedDownload) {
    Write-Host "Downloading prebuilt chatmail/core $CoreVersion (win64)..."
    $TmpBin = "$CoreBin.tmp"
    Invoke-WebRequest -Uri $CoreUrl -OutFile $TmpBin
    $actual = (Get-FileHash -Path $TmpBin -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($actual -ne $CoreSha) {
        Remove-Item -Force $TmpBin -ErrorAction SilentlyContinue
        throw "SHA-256 mismatch for $CoreUrl (expected $CoreSha, got $actual)"
    }
    Move-Item -Force $TmpBin $CoreBin
}

# Smoke-test bundled Core RPC binary on Windows
python -c @"
import json, os, subprocess, sys, tempfile
with tempfile.TemporaryDirectory() as d:
    env = os.environ.copy()
    env["DC_ACCOUNTS_PATH"] = d
    p = subprocess.Popen([sys.argv[1]], env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
    p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": 1, "method": "get_system_info", "params": []}) + "\n")
    p.stdin.flush()
    res = json.loads(p.stdout.readline())
    p.terminate()
    p.wait(timeout=5)
    print("Verified Windows Core RPC:", res["result"]["deltachat_core_version"])
"@ "$CoreBin"
if ($LASTEXITCODE -ne 0) {
    throw "The bundled Core RPC server failed its smoke test"
}

# 2. Assemble portable Deltagram folder
$BundleName = "Deltagram-$Version-windows-x64"
$StageDir = Join-Path $DistDir $BundleName
if (Test-Path $StageDir) {
    Remove-Item -Recurse -Force $StageDir
}
New-Item -ItemType Directory -Force -Path $StageDir | Out-Null

Copy-Item -Path $ExeSrc -Destination (Join-Path $StageDir "Deltagram.exe")
Copy-Item -Path $CoreBin -Destination (Join-Path $StageDir "deltachat-rpc-server.exe")

# Copy any side-by-side runtime DLLs or modules folder generated next to Telegram.exe
Get-ChildItem -Path $ExeDir -Filter "*.dll" -ErrorAction SilentlyContinue | ForEach-Object {
    Copy-Item -Path $_.FullName -Destination $StageDir
}
$ModulesSrc = Join-Path $ExeDir "modules"
if (Test-Path $ModulesSrc) {
    Copy-Item -Recurse -Path $ModulesSrc -Destination (Join-Path $StageDir "modules")
}

# 3. Create portable ZIP + SHA-256
$ZipPath = Join-Path $DistDir "$BundleName.zip"
if (Test-Path $ZipPath) {
    Remove-Item -Force $ZipPath
}
Compress-Archive -Path $StageDir -DestinationPath $ZipPath -CompressionLevel Optimal

$ZipHash = (Get-FileHash -Path $ZipPath -Algorithm SHA256).Hash.ToLowerInvariant()
$ShaPath = "$ZipPath.sha256"
Set-Content -Path $ShaPath -Value "$ZipHash  $BundleName.zip" -NoNewline -Encoding Ascii
Add-Content -Path $ShaPath -Value "`n" -NoNewline -Encoding Ascii

$ZipSizeMB = [math]::Round((Get-Item $ZipPath).Length / 1MB, 2)
Write-Host "Built Windows portable package: $ZipPath ($ZipSizeMB MB)"
