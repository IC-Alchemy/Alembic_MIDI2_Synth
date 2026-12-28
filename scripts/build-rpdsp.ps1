# Builds the rpDSPx86 submodule's host checks and DarkReverb benchmark with clang-cl
# into build-clang\rpdsp-build (build-ryzen\rpdsp-build with -Zen3), then runs the
# benchmark. By default the build is portable (RPDSPX86_CPU=portable); pass -Zen3 to
# tune for AMD Zen 3. Alembic itself doesn't need this step: build-alembic.ps1
# builds against the same submodule.
# Needs Visual Studio 2022 or newer with the x64 C++ tools and the clang-cl component.

param(
    [switch]$Zen3
)

$ErrorActionPreference = 'Stop'

function Invoke-Checked {
    param([string]$Command, [string[]]$Arguments)
    & $Command @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Command failed with exit code $LASTEXITCODE." }
}

$root = Split-Path -Parent $PSScriptRoot
$cpu = if ($Zen3) { 'znver3' } else { 'portable' }
$dspSource = Join-Path $root 'external\rpDSPx86'
$dspBuild = Join-Path $root $(if ($Zen3) { 'build-ryzen\rpdsp-build' } else { 'build-clang\rpdsp-build' })
if (-not (Test-Path -LiteralPath (Join-Path $dspSource 'src\rpdspx86\knob_bank.h'))) {
    Invoke-Checked git @('-C', $root, 'submodule', 'update', '--init', 'external/rpDSPx86')
}

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vsPath = & $vswhere -latest -products '*' -version '[17.0,)' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) { throw 'Visual Studio 2022 or newer with x64 C++ build tools was not found.' }
& (Join-Path $vsPath 'Common7\Tools\Launch-VsDevShell.ps1') -Arch amd64 -HostArch amd64 -SkipAutomaticLocation

Invoke-Checked cmake @('-S', $dspSource, '-B', $dspBuild, '-G', 'Ninja', '-DCMAKE_CXX_COMPILER=clang-cl', '-DCMAKE_BUILD_TYPE=Release', "-DRPDSPX86_CPU=$cpu", '-DRPDSPX86_BUILD_TESTS=ON', '-DRPDSPX86_BUILD_BENCHMARKS=ON')
Invoke-Checked cmake @('--build', $dspBuild)
Invoke-Checked (Join-Path $dspBuild 'dark_reverb_benchmark.exe')
