# Builds Alembic on Windows with clang-cl, tuned for AMD Zen 3 (-march=znver3),
# against the rpDSPx86 checkout that build-rpdsp-znver3.ps1 leaves in build-ryzen\.
# The result is fast on Zen 3 and newer but may not start on other CPUs, so don't
# hand these binaries out. For a portable build, follow the README.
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
if (-not (Test-Path -LiteralPath (Join-Path $dspSource 'src\rpdsp\knob_bank.h'))) {
    throw 'rpDSPx86 was not found. Run scripts\build-rpdsp-znver3.ps1 first.'
}

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vsPath = & $vswhere -latest -products '*' -version '[17.0,18.0)' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) { throw 'Visual Studio 2022 with x64 C++ build tools was not found.' }
& (Join-Path $vsPath 'Common7\Tools\Launch-VsDevShell.ps1') -Arch amd64 -HostArch amd64 -SkipAutomaticLocation

Invoke-Checked cmake @('-S', $root, '-B', $build, '-G', 'Ninja', '-DCMAKE_CXX_COMPILER=clang-cl', '-DCMAKE_BUILD_TYPE=Release', '-DALEMBIC_BUILD_APP=ON', '-DALEMBIC_BUILD_TESTS=ON', "-DALEMBIC_RPDSP_DIR=$dspSource", '-DCMAKE_CXX_FLAGS_RELEASE=/O2 /Ob2 /DNDEBUG /clang:-march=znver3')
Invoke-Checked cmake @('--build', $build)
Invoke-Checked ctest @('--test-dir', $build, '--output-on-failure')
Write-Host "App: $(Join-Path $build 'Alembic.exe')"
