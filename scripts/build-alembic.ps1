# Builds Alembic on Windows with clang-cl against the rpDSPx86 submodule in
# external\rpDSPx86. By default the build is portable (RPDSPX86_CPU=portable), so the
# binaries run on any x86-64 CPU. Pass -Zen3 to tune for AMD Zen 3
# (RPDSPX86_CPU=znver3): faster on Zen 3 and newer, but the binaries may not start
# on other CPUs, so don't hand them out. The CPU profile reaches every target
# that links rpDSPx86.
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
$build = Join-Path $root $(if ($Zen3) { 'build-ryzen' } else { 'build-clang' })
$dspSource = Join-Path $root 'external\rpDSPx86'
if (-not (Test-Path -LiteralPath (Join-Path $dspSource 'src\rpdspx86\knob_bank.h'))) {
    Invoke-Checked git @('-C', $root, 'submodule', 'update', '--init', 'external/rpDSPx86')
}

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vsPath = & $vswhere -latest -products '*' -version '[17.0,)' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) { throw 'Visual Studio 2022 or newer with x64 C++ build tools was not found.' }
& (Join-Path $vsPath 'Common7\Tools\Launch-VsDevShell.ps1') -Arch amd64 -HostArch amd64 -SkipAutomaticLocation

# A build-ryzen made by the old script pointed at its own rpDSPx86 clone and set
# -march by hand; reset both so the submodule and RPDSPX86_CPU take over.
Invoke-Checked cmake @('-S', $root, '-B', $build, '-G', 'Ninja', '-DCMAKE_CXX_COMPILER=clang-cl', '-DCMAKE_BUILD_TYPE=Release', '-DALEMBIC_BUILD_APP=ON', '-DALEMBIC_BUILD_TESTS=OFF', "-DALEMBIC_RPDSP_DIR=$dspSource", "-DRPDSPX86_CPU=$cpu", '-DCMAKE_CXX_FLAGS_RELEASE=/O2 /Ob2 /DNDEBUG')
Invoke-Checked cmake @('--build', $build)
Write-Host "App: $(Join-Path $build 'Alembic.exe')"
