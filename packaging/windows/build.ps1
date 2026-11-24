<#
.SYNOPSIS
  Build, test and package Strata Player for Windows x64 (MSVC 2022 + vcpkg + Inno Setup 6).
.DESCRIPTION
  Produces out\StrataPlayer-Setup-<ver>.exe. Run from a "x64 Native Tools Command Prompt for VS 2022"
  or let the script import the MSVC environment itself (it does so when cl.exe is not on PATH).
  NOT run on the author's machine (macOS) - first real run needs a Windows host / CI runner.
.PARAMETER VcpkgRoot   vcpkg checkout (default: $env:VCPKG_ROOT, else .\vcpkg is cloned/bootstrapped)
.PARAMETER SkipTests   skip ctest
.PARAMETER NdiSdkDir   forwarded as -DLP_NDI_SDK_DIR
Environment (optional signing): LP_SIGN_PFX (path to .pfx) + LP_SIGN_PASSWORD, or LP_SIGN_COMMAND (full
signtool command line using $f as the file placeholder, e.g. for Azure Trusted Signing / HSM).
#>
[CmdletBinding()]
param(
  [string]$VcpkgRoot = $env:VCPKG_ROOT,
  [string]$BuildDir = "build-win",
  [switch]$SkipTests,
  [string]$NdiSdkDir = $env:LP_NDI_SDK_DIR,   # CI: set when the NDI SDK was installed
  [string]$VcRedist = ""
)
$ErrorActionPreference = "Stop"
Set-StrictMode -Version Latest
$Repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
Set-Location $Repo

function Invoke-Native([string]$What, [scriptblock]$Cmd) {
  & $Cmd
  if ($LASTEXITCODE -ne 0) { throw "$What failed with exit code $LASTEXITCODE" }
}

# --- version from CMakeLists.txt
$m = Select-String -Path "CMakeLists.txt" -Pattern '^project\(StrataPlayer VERSION ([0-9.]+)' | Select-Object -First 1
if (-not $m) { throw "cannot read version from CMakeLists.txt" }
$Version = $m.Matches[0].Groups[1].Value
Write-Host "== Strata Player $Version"

# --- MSVC environment
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
  $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
  $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
  if (-not $vs) { throw "Visual Studio 2022 with the C++ workload was not found" }
  Import-Module "$vs\Common7\Tools\Microsoft.VisualStudio.DevShell.dll"
  Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments "-arch=x64 -host_arch=x64"
}
# Ninja: the one on PATH, else the copy Visual Studio ships with its "C++ CMake tools" component
if (-not (Get-Command ninja.exe -ErrorAction SilentlyContinue)) {
  $vsRoot = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath
  $vsNinja = Join-Path $vsRoot "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja"
  if (Test-Path (Join-Path $vsNinja "ninja.exe")) { $env:PATH = "$vsNinja;$env:PATH" }
  else { throw "ninja.exe not found: winget install Ninja-build.Ninja, or add the VS 'C++ CMake tools' component" }
}

# --- vcpkg
if (-not $VcpkgRoot) { $VcpkgRoot = Join-Path $Repo "vcpkg" }
if (-not (Test-Path (Join-Path $VcpkgRoot "vcpkg.exe"))) {
  if (-not (Test-Path $VcpkgRoot)) { Invoke-Native "git clone vcpkg" { git clone https://github.com/microsoft/vcpkg $VcpkgRoot } }
  Invoke-Native "bootstrap vcpkg" { & (Join-Path $VcpkgRoot "bootstrap-vcpkg.bat") -disableMetrics }
}
$env:VCPKG_ROOT = $VcpkgRoot
if (-not $env:VCPKG_DEFAULT_BINARY_CACHE) { $env:VCPKG_DEFAULT_BINARY_CACHE = Join-Path $Repo ".vcpkg-cache" }
# vcpkg rejects a cache path that does not exist (e.g. CI sets the variable but has no cache to restore yet)
New-Item -ItemType Directory -Force $env:VCPKG_DEFAULT_BINARY_CACHE | Out-Null
# dynamic DLLs (Qt is LGPL, FFmpeg GPL must stay replaceable), release only: halves the dependency build time
$Triplet = "x64-windows-release"

# --- configure + build (manifest mode installs deps from vcpkg.json)
$cfg = @("-S", ".", "-B", $BuildDir, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
         "-DCMAKE_TOOLCHAIN_FILE=$VcpkgRoot\scripts\buildsystems\vcpkg.cmake",
         "-DVCPKG_TARGET_TRIPLET=$Triplet", "-DVCPKG_HOST_TRIPLET=$Triplet", "-DLP_BUILD_GUI=ON", "-DLP_BUILD_TESTS=ON")
if ($NdiSdkDir) { $cfg += "-DLP_NDI_SDK_DIR=$NdiSdkDir" }
Invoke-Native "cmake configure" { cmake @cfg }
$Installed = Join-Path (Resolve-Path $BuildDir) "vcpkg_installed\$Triplet"
Invoke-Native "cmake build" { cmake --build $BuildDir }

if (-not $SkipTests) {
  Write-Host "== ctest"
  $env:PATH = "$Installed\bin;$env:PATH"
  $env:QT_QPA_PLATFORM = "offscreen"
  $ctestArgs = @("--test-dir", $BuildDir, "--output-on-failure")
  # same option as the Linux build scripts: skip known-bad tests, e.g. timing benchmarks on slow CI runners
  if ($env:CTEST_EXCLUDE_REGEX) { $ctestArgs += @("-E", $env:CTEST_EXCLUDE_REGEX) }
  Invoke-Native "ctest" { ctest @ctestArgs }
}

# --- stage: install, windeployqt, FFmpeg + dependency DLLs, license
$Stage = Join-Path $Repo "out\win-stage"
if (Test-Path $Stage) { Remove-Item -Recurse -Force $Stage }
New-Item -ItemType Directory -Force $Stage | Out-Null
Invoke-Native "cmake install" { cmake --install $BuildDir --prefix $Stage }

$exe = Join-Path $Stage "Strata Player.exe"
if (-not (Test-Path $exe)) { throw "expected $exe after install (check OUTPUT_NAME of strata-player)" }
$windeployqt = Join-Path $Installed "tools\Qt6\bin\windeployqt.exe"
if (-not (Test-Path $windeployqt)) { $windeployqt = (Get-Command windeployqt.exe -ErrorAction Stop).Source }
Invoke-Native "windeployqt" { & $windeployqt --release --no-translations --no-system-d3d-compiler --no-compiler-runtime --dir $Stage $exe }

# FFmpeg + transitive DLLs (vcpkg's applocal step normally already copied them next to the exes in the build dir)
$srcBin = Get-ChildItem -Recurse $BuildDir -Filter "Strata Player.exe" | Select-Object -First 1
$dllDirs = @($srcBin.Directory.FullName, "$Installed\bin")
foreach ($d in $dllDirs) {
  Get-ChildItem $d -Filter *.dll -ErrorAction SilentlyContinue | ForEach-Object {
    if (-not (Test-Path (Join-Path $Stage $_.Name))) { Copy-Item $_.FullName $Stage }
  }
}
Copy-Item "$Repo\LICENSE-THIRD-PARTY.md" "$Stage\LICENSE-THIRD-PARTY.txt" -Force
foreach ($need in "avformat-*.dll", "avcodec-*.dll", "avutil-*.dll", "swscale-*.dll", "swresample-*.dll", "Qt6Core.dll", "Qt6Widgets.dll", "Qt6Multimedia.dll") {
  if (-not (Get-ChildItem $Stage -Filter $need)) { throw "missing $need in staged files" }
}

# --- smoke test the staged tree (clean PATH so only bundled DLLs resolve)
$sample = Join-Path $Repo "out\lp-smoke.ts"
$ffmpegExe = Join-Path $Installed "tools\ffmpeg\ffmpeg.exe"
if ((Test-Path $ffmpegExe) -and -not (Test-Path $sample)) {
  & $ffmpegExe -hide_banner -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=25 -t 3 -c:v mpeg2video -f mpegts $sample
}
$savedPath = $env:PATH
$env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
try {
  Invoke-Native "strata-cli --version" { & "$Stage\strata-cli.exe" --version }
  if (Test-Path $sample) { Invoke-Native "strata-cli --probe" { & "$Stage\strata-cli.exe" --probe $sample } }
} finally { $env:PATH = $savedPath }

# --- VC++ redistributable
$redistDir = Join-Path $Repo "out\win-redist"
New-Item -ItemType Directory -Force $redistDir | Out-Null
if (-not $VcRedist) {
  $VcRedist = Get-ChildItem "$env:VCINSTALLDIR\Redist\MSVC\*\vc_redist.x64.exe" -ErrorAction SilentlyContinue |
              Sort-Object FullName -Descending | Select-Object -First 1 -ExpandProperty FullName
}
if (-not $VcRedist -or -not (Test-Path $VcRedist)) {
  Write-Host "Downloading vc_redist.x64.exe from aka.ms/vs/17/release"
  $VcRedist = Join-Path $redistDir "vc_redist.x64.exe"
  Invoke-WebRequest "https://aka.ms/vs/17/release/vc_redist.x64.exe" -OutFile $VcRedist
}
Copy-Item $VcRedist (Join-Path $redistDir "vc_redist.x64.exe") -Force

# --- code signing (optional): sign exe/dlls in the stage, then the installer via ISCC /S
$iscc = Get-Command ISCC.exe -ErrorAction SilentlyContinue
if (-not $iscc) { $iscc = Get-Item "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe", "$env:ProgramFiles\Inno Setup 6\ISCC.exe" -ErrorAction SilentlyContinue | Select-Object -First 1 }
if (-not $iscc) { throw "Inno Setup 6 (ISCC.exe) not found: choco install innosetup" }
$isccPath = if ($iscc.PSObject.Properties.Name -contains "Source") { $iscc.Source } else { $iscc.FullName }

$signTemplate = $null
if ($env:LP_SIGN_COMMAND) { $signTemplate = $env:LP_SIGN_COMMAND }
elseif ($env:LP_SIGN_PFX) {
  $signTemplate = "signtool.exe sign /fd SHA256 /tr http://timestamp.digicert.com /td SHA256 /f `"$($env:LP_SIGN_PFX)`" /p `"$($env:LP_SIGN_PASSWORD)`" `$f"
}
if ($signTemplate) {
  Write-Host "== signing staged binaries"
  Get-ChildItem $Stage -Include *.exe, *.dll -Recurse |
    Where-Object { $_.Name -notmatch '^(Qt6|av|sw|vcruntime|msvcp|concrt)' -or $_.Name -like 'Strata*' } |
    ForEach-Object { Invoke-Expression ($signTemplate -replace '\$f', "`"$($_.FullName)`"") ; if ($LASTEXITCODE) { throw "signing $($_.Name) failed" } }
}

# --- installer
$out = Join-Path $Repo "out"
$isArgs = @("/DAppVersion=$Version", "/DStageDir=$Stage", "/DRedistDir=$redistDir", "/DOutDir=$out",
            "/DIconFile=$Repo\packaging\icons\StrataPlayer.ico")
if ($signTemplate) { $isArgs += "/DSIGN"; $isArgs += "/Slp=$($signTemplate -replace '\$f', '$f')" }
$isArgs += "$Repo\packaging\windows\StrataPlayer.iss"
Invoke-Native "ISCC" { & $isccPath @isArgs }

$setup = Join-Path $out "StrataPlayer-Setup-$Version.exe"
if (-not (Test-Path $setup)) { throw "installer not produced" }
Get-Item $setup | Format-List Name, Length
Write-Host "DONE: $setup"
