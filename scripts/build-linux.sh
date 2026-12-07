#!/usr/bin/env bash
# Builds Alembic on Linux: the core and alembic-render (without building or running tests).
# With --win it cross-compiles the Windows app with MinGW-w64 instead.
#
#   scripts/build-linux.sh                 Release build in build/
#   scripts/build-linux.sh --debug         Debug build in build-debug/
#   scripts/build-linux.sh --asan          AddressSanitizer + UBSan in build-asan/
#   scripts/build-linux.sh --tsan          ThreadSanitizer in build-tsan/
#   scripts/build-linux.sh --win           Alembic.exe and friends in build-win/ (not run)
#   scripts/build-linux.sh --znver3        Tune for AMD Zen 3 (not portable)
#
# By default the build is portable (RPDSPX86_CPU=portable), so it runs on any x86-64
# CPU. More options: --help.
set -euo pipefail

usage() {
  cat <<'EOF'
Usage: scripts/build-linux.sh [options]

Build type (pick one; default Release):
  --debug            Debug build (build-debug/)
  --asan             AddressSanitizer + UndefinedBehaviorSanitizer (build-asan/)
  --tsan             ThreadSanitizer (build-tsan/)
  --win              Cross-compile the Windows app with MinGW-w64 (build-win/)

Other options:
  --znver3           Tune for AMD Zen 3 (RPDSPX86_CPU=znver3; needs Clang or GCC)
  --cpu PROFILE      rpDSPx86 CPU profile: portable (default), avx2, znver1..znver5
  --native           Add -march=native to every target (instead of --cpu)
  --clean            Delete the build directory first
  --build-dir DIR    Use DIR instead of the default build directory
  --rpdsp DIR        Use an existing rpDSPx86 checkout instead of external/rpDSPx86
  -j, --jobs N       Parallel build jobs (default: all cores)
  -h, --help         Show this help
EOF
}

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
mode=release
native=0
cpu=portable

clean=0
build_dir=""
rpdsp_dir=""
jobs="$(nproc 2>/dev/null || echo 4)"

while [[ $# -gt 0 ]]; do
  case "$1" in
    --debug) mode=debug ;;
    --asan) mode=asan ;;
    --tsan) mode=tsan ;;
    --win) mode=win ;;
    --znver3) cpu=znver3 ;;
    --cpu) cpu="${2:?--cpu needs a profile}"; shift ;;
    --native) native=1 ;;
    --clean) clean=1 ;;
    --build-dir) build_dir="${2:?--build-dir needs a directory}"; shift ;;
    --rpdsp) rpdsp_dir="${2:?--rpdsp needs a directory}"; shift ;;
    -j|--jobs) jobs="${2:?--jobs needs a number}"; shift ;;
    -j*) jobs="${1#-j}" ;;
    -h|--help) usage; exit 0 ;;
    *) echo "Unknown option: $1" >&2; usage >&2; exit 2 ;;
  esac
  shift
done

say() { printf '\033[1;33m==>\033[0m %s\n' "$*"; }
die() { printf '\033[1;31merror:\033[0m %s\n' "$*" >&2; exit 1; }
need() { command -v "$1" >/dev/null 2>&1 || die "$1 not found. $2"; }

# -march=native and a fixed rpDSPx86 profile would fight over the same flag.
if [[ $native -eq 1 && "$cpu" != portable ]]; then
  die "--native and --cpu/--znver3 are mutually exclusive"
fi

# ---------------------------------------------------------------- tools
need cmake "Install it, e.g. sudo apt install cmake"
generator="Unix Makefiles"
if command -v ninja >/dev/null 2>&1; then generator="Ninja"; fi

cmake_args=(-S "$root" -G "$generator")
case "$mode" in
  release) default_dir=build;       cmake_args+=(-DCMAKE_BUILD_TYPE=Release) ;;
  debug)   default_dir=build-debug; cmake_args+=(-DCMAKE_BUILD_TYPE=Debug) ;;
  asan)    default_dir=build-asan;  cmake_args+=(-DCMAKE_BUILD_TYPE=RelWithDebInfo "-DALEMBIC_SANITIZE=address,undefined") ;;
  tsan)    default_dir=build-tsan;  cmake_args+=(-DCMAKE_BUILD_TYPE=RelWithDebInfo -DALEMBIC_SANITIZE=thread) ;;
  win)
    default_dir=build-win
    need x86_64-w64-mingw32-g++-posix "Install MinGW-w64, e.g. sudo apt install g++-mingw-w64-x86-64"
    cmake_args+=(-DCMAKE_BUILD_TYPE=Release "-DCMAKE_TOOLCHAIN_FILE=$root/cmake/mingw-w64-x86_64.cmake")
    ;;
esac
if [[ "$mode" != win ]]; then
  command -v "${CXX:-c++}" >/dev/null 2>&1 || die "No C++ compiler found. Install one, e.g. sudo apt install g++"
fi
if [[ $native -eq 1 ]]; then
  if [[ "$mode" == win ]]; then
    say "--native ignored for --win: -march=native would target the build host, not Windows"
  else
    cmake_args+=(-DCMAKE_CXX_FLAGS=-march=native)
  fi
fi
cmake_args+=(-DALEMBIC_BUILD_TESTS=OFF "-DRPDSPX86_CPU=$cpu")

build_dir="${build_dir:-$root/$default_dir}"
case "$build_dir" in /*) ;; *) build_dir="$PWD/$build_dir" ;; esac
cmake_args+=(-B "$build_dir")

# ---------------------------------------------------------------- rpDSPx86
# Priority: --rpdsp, then the submodule, then a clone at the submodule's pinned commit.
has_rpdsp() { [[ -f "$1/src/rpdspx86/knob_bank.h" && -f "$1/CMakeLists.txt" ]]; }
if [[ -n "$rpdsp_dir" ]]; then
  has_rpdsp "$rpdsp_dir" || die "--rpdsp $rpdsp_dir must contain src/rpdspx86/knob_bank.h and CMakeLists.txt"
elif has_rpdsp "$root/external/rpDSPx86"; then
  rpdsp_dir="$root/external/rpDSPx86"
else
  need git "Install it, e.g. sudo apt install git"
  say "rpDSPx86 submodule missing: trying git submodule update --init"
  if git -C "$root" submodule update --init external/rpDSPx86 && has_rpdsp "$root/external/rpDSPx86"; then
    rpdsp_dir="$root/external/rpDSPx86"
  else
    # Read the index gitlink, just as submodule update does.
    rpdsp_dir="$build_dir/rpDSPx86"
    pinned="$(git -C "$root" rev-parse --verify :external/rpDSPx86 2>/dev/null || true)"
    if [[ ! -e "$rpdsp_dir/.git" ]]; then
      say "Cloning rpDSPx86 into $rpdsp_dir"
      rm -rf "$rpdsp_dir"
      mkdir -p "$build_dir"
      git clone --depth 1 https://github.com/IC-Alchemy/rpDSPx86.git "$rpdsp_dir"
    fi
    if [[ -n "$pinned" && "$(git -C "$rpdsp_dir" rev-parse HEAD)" != "$pinned" ]]; then
      say "Checking out the pinned rpDSPx86 commit ${pinned:0:12}"
      git -C "$rpdsp_dir" checkout -q --detach "$pinned" 2>/dev/null ||
        { git -C "$rpdsp_dir" fetch --depth 1 origin "$pinned" && git -C "$rpdsp_dir" checkout -q --detach "$pinned"; } ||
        die "Could not check out the pinned rpDSPx86 commit $pinned"
    fi
    has_rpdsp "$rpdsp_dir" || die "rpDSPx86 checkout in $rpdsp_dir looks incomplete"
  fi
fi
cmake_args+=("-DALEMBIC_RPDSP_DIR=$rpdsp_dir")

# ---------------------------------------------------------------- build
if [[ $clean -eq 1 && -d "$build_dir" ]]; then
  say "Cleaning $build_dir"
  # Keep a cloned rpDSPx86 so a clean build does not download it again.
  find "$build_dir" -mindepth 1 -maxdepth 1 ! -name rpDSPx86 -exec rm -rf {} +
fi

say "Configuring ($mode, $generator) in $build_dir"
cmake "${cmake_args[@]}"
say "Building with $jobs jobs"
cmake --build "$build_dir" --parallel "$jobs"


say "Done"
if [[ "$mode" == win ]]; then
  for exe in Alembic.exe alembic-render.exe; do
    [[ -f "$build_dir/$exe" ]] && echo "  $build_dir/$exe"
  done
else
  echo "  $build_dir/alembic-render --preset \"Funk Clav\" -o clav.wav"
fi
exit 0
