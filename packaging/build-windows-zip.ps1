<#
.SYNOPSIS
Assembles a self-contained Windows x86_64 portable zip bundle for RomMulus:
  dist\rommulus-<version>-windows-x86_64.zip
  dist\rommulus-<version>-windows-x86_64.zip.sha256

.DESCRIPTION
Mirrors packaging/build-tarball.sh for Windows x86_64:
  - bin\rommulus.cmd            Windows launcher (seeds cores into %LOCALAPPDATA%\RomMulus\data\cores)
  - RomMulus.cmd                Top-level convenience wrapper -> bin\rommulus.cmd
  - bin\rommulus_player.exe     Native SDL3 libretro player
  - lib\runtime\                Self-contained jlink Java 17 runtime
  - lib\rommulus\app.jar        Compose Desktop application jar
  - lib\rommulus\lib\*.jar      Runtime classpath jars
  - lib\rommulus\cores\*.dll    Vendored Windows x86_64 libretro cores
  - share\rommulus\...          Fonts, controller art, Dolphin Sys, LRPS2 GameIndex, PACKAGE.sha256
  - share\licenses\rommulus\    License notices
#>
[CmdletBinding()]
param(
    [string]$Version = $env:ROMMULUS_VERSION,
    [string]$PlayerBuildDir = "",
    [string]$AppJar = "",
    [string]$AppLibDir = "",
    [string]$RuntimeDir = "",
    [string]$OutDir = ""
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

if (-not $PlayerBuildDir) { $PlayerBuildDir = Join-Path $RepoRoot "build\player" }
if (-not $AppJar)         { $AppJar         = Join-Path $RepoRoot "desktop\build\libs\desktop.jar" }
if (-not $AppLibDir)      { $AppLibDir      = Join-Path $RepoRoot "desktop\build\runtime-libs" }
if (-not $RuntimeDir)     { $RuntimeDir     = Join-Path $RepoRoot "build\runtime" }
if (-not $OutDir)         { $OutDir         = Join-Path $RepoRoot "dist" }

$PlayerExe = Join-Path $PlayerBuildDir "rommulus_player.exe"
if (-not (Test-Path $PlayerExe)) {
    throw "Player binary not found: $PlayerExe"
}
if (-not (Test-Path $AppJar)) {
    throw "Desktop app jar not found: $AppJar — run gradlew :desktop:jar first"
}
if (-not (Test-Path $AppLibDir)) {
    throw "Desktop runtime libs not found: $AppLibDir — run gradlew :desktop:copyRuntimeClasspath first"
}
if (-not (Test-Path (Join-Path $RuntimeDir "bin\java.exe"))) {
    throw "jlink JVM runtime not found at $RuntimeDir (missing bin\java.exe)"
}

$CoreDlls = Get-ChildItem -Path $PlayerBuildDir -Filter "*_core.dll" -File
if ($CoreDlls.Count -eq 0) {
    throw "No core DLLs (*_core.dll) found in $PlayerBuildDir"
}

$StageRoot = Join-Path $env:TEMP ("rommulus-win-stage-" + [guid]::NewGuid().ToString("N"))
$BundleDirName = "rommulus-$Version-windows-x86_64"
$Stage = Join-Path $StageRoot $BundleDirName

try {
    New-Item -ItemType Directory -Force -Path `
        (Join-Path $Stage "bin"), `
        (Join-Path $Stage "lib\runtime"), `
        (Join-Path $Stage "lib\rommulus\lib"), `
        (Join-Path $Stage "lib\rommulus\cores"), `
        (Join-Path $Stage "share\rommulus\controllers") | Out-Null

    # --- Top-level + bin/ ---
    Copy-Item (Join-Path $ScriptDir "bin\rommulus.cmd") (Join-Path $Stage "bin\rommulus.cmd")
    Set-Content -Path (Join-Path $Stage "RomMulus.cmd") -Encoding Ascii -Value "@echo off`r`ncall `"%~dp0bin\rommulus.cmd`" %*`r`n"
    $LauncherExe = Join-Path $PlayerBuildDir "RomMulus.exe"
    if (Test-Path $LauncherExe) {
        Copy-Item $LauncherExe (Join-Path $Stage "RomMulus.exe")
    }
    Copy-Item $PlayerExe (Join-Path $Stage "bin\rommulus_player.exe")

    # --- lib/runtime/ (jlink JVM image) ---
    Copy-Item -Recurse -Force (Join-Path $RuntimeDir "*") (Join-Path $Stage "lib\runtime")

    # --- lib/rommulus/ ---
    Copy-Item $AppJar (Join-Path $Stage "lib\rommulus\app.jar")
    $Jars = Get-ChildItem -Path $AppLibDir -Filter "*.jar" -File
    if ($Jars.Count -eq 0) {
        throw "No runtime jars found in $AppLibDir"
    }
    foreach ($jar in $Jars) {
        Copy-Item $jar.FullName (Join-Path $Stage "lib\rommulus\lib\$($jar.Name)")
    }
    foreach ($core in $CoreDlls) {
        Copy-Item $core.FullName (Join-Path $Stage "lib\rommulus\cores\$($core.Name)")
    }

    # --- share/ ---
    $ShareSrc = Join-Path $ScriptDir "share"
    if (Test-Path $ShareSrc) {
        Copy-Item -Recurse -Force (Join-Path $ShareSrc "*") (Join-Path $Stage "share")
    }
    $FontSrc = Join-Path $RepoRoot "third_party\cores\mupen64plus_next\mupen64plus-core\data\font.ttf"
    if (Test-Path $FontSrc) {
        Copy-Item $FontSrc (Join-Path $Stage "share\rommulus\font.ttf")
    }
    $CtrlArtDir = Join-Path $RepoRoot "assets\controllers"
    if (Test-Path $CtrlArtDir) {
        Get-ChildItem -Path $CtrlArtDir -Filter "*.png" -File | ForEach-Object {
            Copy-Item $_.FullName (Join-Path $Stage "share\rommulus\controllers\$($_.Name)")
        }
    }
    $DolphinSys = Join-Path $RepoRoot "third_party\cores\dolphin\Data\Sys"
    if (Test-Path $DolphinSys) {
        New-Item -ItemType Directory -Force -Path (Join-Path $Stage "share\rommulus\dolphin-emu") | Out-Null
        Copy-Item -Recurse -Force $DolphinSys (Join-Path $Stage "share\rommulus\dolphin-emu\Sys")
    }
    $Lrps2GameIndex = Join-Path $RepoRoot "third_party\cores\lrps2\bin\resources\GameIndex.yaml"
    if (Test-Path $Lrps2GameIndex) {
        New-Item -ItemType Directory -Force -Path (Join-Path $Stage "share\rommulus\lrps2\resources") | Out-Null
        Copy-Item $Lrps2GameIndex (Join-Path $Stage "share\rommulus\lrps2\resources\GameIndex.yaml")
    }

    # --- PACKAGE.sha256 over all shipped files ---
    $ManifestPath = Join-Path $Stage "share\rommulus\PACKAGE.sha256"
    $Files = Get-ChildItem -Path $Stage -Recurse -File |
        Where-Object { $_.FullName -ne $ManifestPath } |
        Sort-Object { $_.FullName.Substring($Stage.Length + 1).Replace('\', '/') }
    $ManifestLines = foreach ($file in $Files) {
        $hash = (Get-FileHash -Path $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
        $rel = $file.FullName.Substring($Stage.Length + 1).Replace('\', '/')
        "$hash  $rel"
    }
    [System.IO.File]::WriteAllText($ManifestPath, ($ManifestLines -join "`n") + "`n", [System.Text.UTF8Encoding]::new($false))

    # --- Compress portable zip ---
    New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
    $ZipPath = Join-Path $OutDir "$BundleDirName.zip"
    if (Test-Path $ZipPath) { Remove-Item -Force $ZipPath }
    Compress-Archive -Path $Stage -DestinationPath $ZipPath -CompressionLevel Optimal

    $ZipHash = (Get-FileHash -Path $ZipPath -Algorithm SHA256).Hash.ToLowerInvariant()
    $ShaPath = "$ZipPath.sha256"
    [System.IO.File]::WriteAllText($ShaPath, "$ZipHash  $BundleDirName.zip`n", [System.Text.UTF8Encoding]::new($false))

    Write-Output "Built $ZipPath ($([math]::Round((Get-Item $ZipPath).Length / 1MB, 1)) MB)"
    Write-Output "Cores bundled: $($CoreDlls.Count)"
    Write-Output "SHA-256: $ZipHash"
} finally {
    if (Test-Path $StageRoot) {
        Remove-Item -Recurse -Force $StageRoot -ErrorAction SilentlyContinue
    }
}
