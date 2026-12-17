<#
.SYNOPSIS
Builds the distributable Windows x86_64 installer executable using Inno Setup 6:
  <OutDir>\rommulus-<version>-windows-x86_64-setup.exe
  <OutDir>\rommulus-<version>-windows-x86_64-setup.exe.sha256

.DESCRIPTION
Extracts the assembled portable zip (from packaging/build-windows-zip.ps1) into
a staging directory and compiles packaging/windows/rommulus.iss via ISCC.exe.
#>
[CmdletBinding()]
param(
    [string]$Version = $env:ROMMULUS_VERSION,
    [string]$ZipPath = "",
    [string]$OutDir = "",
    [string]$IsccPath = ""
)

$ErrorActionPreference = "Stop"

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$RepoRoot = (Resolve-Path (Join-Path $ScriptDir "..")).Path

if (-not $Version) {
    $mainKt = Join-Path $RepoRoot "desktop\src\main\kotlin\com\romm\desktop\Main.kt"
    if ((Test-Path $mainKt) -and ((Get-Content $mainKt -Raw) -match 'private const val APP_VERSION = "([^"]+)"')) {
        $Version = $Matches[1]
    } else {
        throw "Version not specified and APP_VERSION could not be read from $mainKt"
    }
}

if (-not $OutDir)  { $OutDir  = Join-Path $RepoRoot "build\dist" }
if (-not $ZipPath) { $ZipPath = Join-Path $OutDir "rommulus-$Version-windows-x86_64.zip" }

if (-not (Test-Path $ZipPath)) {
    throw "Portable zip not found at $ZipPath — run packaging/build-windows-zip.ps1 first."
}

if (-not $IsccPath) {
    $candidates = @(
        (Get-Command "ISCC.exe" -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source),
        "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
        "$env:ProgramFiles\Inno Setup 6\ISCC.exe",
        "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe"
    ) | Where-Object { $_ -and (Test-Path $_) }
    $IsccPath = $candidates | Select-Object -First 1
}
if (-not $IsccPath) {
    throw "Inno Setup 6 (ISCC.exe) not found. Install Inno Setup 6 or pass -IsccPath."
}

$StageParent = Join-Path $env:TEMP ("rommulus-iss-stage-" + [guid]::NewGuid().ToString("N"))
$BundleDirName = "rommulus-$Version-windows-x86_64"
$StageDir = Join-Path $StageParent $BundleDirName

try {
    Expand-Archive -Path $ZipPath -DestinationPath $StageParent -Force
    if (-not (Test-Path (Join-Path $StageDir "RomMulus.exe"))) {
        throw "Expected RomMulus.exe inside extracted bundle at $StageDir"
    }

    $IssScript = Join-Path $ScriptDir "windows\rommulus.iss"
    $IconFile  = Join-Path $ScriptDir "windows\rommulus.ico"
    New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
    $OutDir = (Resolve-Path $OutDir).Path

    & $IsccPath `
        "/DAppVersion=$Version" `
        "/DStageDir=$StageDir" `
        "/DOutDir=$OutDir" `
        "/DIconFile=$IconFile" `
        $IssScript
    if ($LASTEXITCODE -ne 0) {
        throw "ISCC.exe failed with exit code $LASTEXITCODE"
    }

    $SetupExe = Join-Path $OutDir "rommulus-$Version-windows-x86_64-setup.exe"
    if (-not (Test-Path $SetupExe)) {
        throw "Expected installer output not found: $SetupExe"
    }
    $Hash = (Get-FileHash -Path $SetupExe -Algorithm SHA256).Hash.ToLowerInvariant()
    [System.IO.File]::WriteAllText(
        "$SetupExe.sha256",
        "$Hash  rommulus-$Version-windows-x86_64-setup.exe`n",
        [System.Text.UTF8Encoding]::new($false)
    )
    Write-Output "Built $SetupExe ($([math]::Round((Get-Item $SetupExe).Length / 1MB, 1)) MB)"
    Write-Output "SHA-256: $Hash"
} finally {
    if (Test-Path $StageParent) {
        Remove-Item -Recurse -Force $StageParent -ErrorAction SilentlyContinue
    }
}
