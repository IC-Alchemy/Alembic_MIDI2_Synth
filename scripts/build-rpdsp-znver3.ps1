# Clones and builds rpDSPx86 with clang-cl for AMD Zen 3 into build-ryzen\, runs its
# tests and the DarkReverb benchmark. Run this before build-alembic-znver3.ps1.
# Needs Visual Studio 2022 with the x64 C++ tools and the clang-cl component.

$ErrorActionPreference = 'Stop'

function Invoke-Checked {
    param([string]$Command, [string[]]$Arguments)
    & $Command @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Command failed with exit code $LASTEXITCODE." }
}

$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root 'build-ryzen'
$dspSource = Join-Path $build 'rpDSPx86'
$dspBuild = Join-Path $build 'rpdsp-build'

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vsPath = & $vswhere -latest -products '*' -version '[17.0,18.0)' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) { throw 'Visual Studio 2022 with x64 C++ build tools was not found.' }
& (Join-Path $vsPath 'Common7\Tools\Launch-VsDevShell.ps1') -Arch amd64 -HostArch amd64 -SkipAutomaticLocation

if (-not (Test-Path -LiteralPath $dspSource)) {
    New-Item -ItemType Directory -Path $build -Force | Out-Null
    Invoke-Checked git @('clone', '--depth', '1', 'https://github.com/IC-Alchemy/rpDSPx86.git', $dspSource)
}

Invoke-Checked cmake @('-S', $dspSource, '-B', $dspBuild, '-G', 'Ninja', '-DCMAKE_CXX_COMPILER=clang-cl', '-DCMAKE_BUILD_TYPE=Release', '-DRPDSP_CPU=znver3', '-DRPDSP_BUILD_BENCHMARKS=ON')
Invoke-Checked cmake @('--build', $dspBuild)
Invoke-Checked ctest @('--test-dir', $dspBuild, '--output-on-failure')
Invoke-Checked (Join-Path $dspBuild 'dark_reverb_benchmark.exe')
