cmake_minimum_required(VERSION 3.20)
project(Alembic VERSION 1.0.0 LANGUAGES CXX)

# The core (engine, modules, MIDI-CI, presets) is portable C++17 so it can be
# built and tested anywhere; the Windows app adds WASAPI, MIDI and Direct2D.
# MSVC builds use C++20 because the Windows MIDI Services projection
# (C++/WinRT) wants coroutines.
if(MSVC)
  set(CMAKE_CXX_STANDARD 20)
else()
  set(CMAKE_CXX_STANDARD 17 CACHE STRING "")
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

option(ALEMBIC_BUILD_TESTS "Build the unit tests" ON)
option(ALEMBIC_BUILD_APP "Build the Windows app (Windows targets only)" ON)
option(ALEMBIC_WMS "Use Windows MIDI Services when its SDK is installed (MSVC only)" ON)
set(ALEMBIC_SANITIZE "" CACHE STRING "GCC/Clang sanitizers for the tests, e.g. address,undefined or thread")
set(ALEMBIC_MIDI2SOUND_DIR "" CACHE PATH "A MIDI2Sound checkout: builds the MIDI-CI interop test against its initiator")
set(ALEMBIC_LAUNCHPAD_DIR "" CACHE PATH "A launchpad-pro-MIDI2 checkout: builds the Initiator interop test against its firmware's MIDI-CI code")
set(ALEMBIC_RPDSP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/external/rpDSPx86" CACHE PATH "rpDSPx86 checkout (git submodule)")

if(NOT EXISTS "${ALEMBIC_RPDSP_DIR}/src/rpdspx86/knob_bank.h" OR
   NOT EXISTS "${ALEMBIC_RPDSP_DIR}/CMakeLists.txt")
  message(FATAL_ERROR "Current rpDSPx86 checkout not found in ${ALEMBIC_RPDSP_DIR}. Run: git submodule update --init external/rpDSPx86, or set ALEMBIC_RPDSP_DIR to a current checkout.")
endif()

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8 /EHsc /Zc:__cplusplus /MP)
else()
  add_compile_options(-Wall -Wextra)
endif()
if(WIN32)
  add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
endif()

if(ALEMBIC_SANITIZE AND NOT MSVC)
  add_compile_options(-fsanitize=${ALEMBIC_SANITIZE} -fno-omit-frame-pointer -g)
  add_link_options(-fsanitize=${ALEMBIC_SANITIZE})
endif()

find_package(Threads REQUIRED)

# rpDSPx86: header-only, every DSP algorithm in Alembic comes from it.
# Its RPDSPX86_CPU profile reaches every target that links rpdspx86. On
# supported compilers, native x86-64 builds default to avx2 when the host has
# AVX2 and FMA. Cross builds, such as the MinGW release zip, default to portable.
# Preserve explicit choices from older Alembic caches and CLI build commands.
if(NOT DEFINED CACHE{RPDSPX86_CPU} AND DEFINED CACHE{RPDSP_CPU})
  set(RPDSPX86_CPU "${RPDSP_CPU}" CACHE STRING "CPU target for rpDSPx86 consumers")
  message(DEPRECATION "RPDSP_CPU has been renamed to RPDSPX86_CPU; use -DRPDSPX86_CPU=${RPDSPX86_CPU} instead.")
endif()
if(NOT DEFINED CACHE{RPDSPX86_CPU} AND NOT CMAKE_CROSSCOMPILING AND CMAKE_SIZEOF_VOID_P EQUAL 8
   AND CMAKE_CXX_COMPILER_ID MATCHES "^(Clang|GNU|MSVC)$"
   AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID MATCHES "^(|[Xx]64)$"
   AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|amd64|x86_64|X86_64)$")
  include(CheckCXXSourceRuns)
  check_cxx_source_runs([=[
#if defined(_MSC_VER)
#include <intrin.h>
#include <immintrin.h>
#if defined(__clang__)
__attribute__((target("xsave")))
#endif
static unsigned long long xcr0() { return _xgetbv(0); }
int main() {
  int r[4];
  __cpuid(r, 0);
  if (r[0] < 7) return 1;
  __cpuid(r, 1);
  const int fma = (r[2] >> 12) & 1, osxsave = (r[2] >> 27) & 1, avx = (r[2] >> 28) & 1;
  if (!fma || !osxsave || !avx || (xcr0() & 6) != 6) return 1;
  __cpuidex(r, 7, 0);
  return (r[1] >> 5) & 1 ? 0 : 1;
}
#else
int main() {
  __builtin_cpu_init();
  return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma") ? 0 : 1;
}
#endif
]=] ALEMBIC_HOST_HAS_AVX2_FMA)
  if(ALEMBIC_HOST_HAS_AVX2_FMA)
    set(RPDSPX86_CPU avx2 CACHE STRING "CPU target for rpDSPx86 consumers")
  endif()
endif()
add_subdirectory("${ALEMBIC_RPDSP_DIR}" "${CMAKE_BINARY_DIR}/rpdspX86")
message(STATUS "Alembic: rpDSPx86 CPU profile ${RPDSPX86_CPU}")

# Pico2Seq's tuning library (MIT), vendored unchanged.
add_library(pico2seq_tuning STATIC
  src/third_party/pico2seq/tuning/Tuning.cpp
  src/third_party/pico2seq/tuning/TuningLibrary.cpp
  src/third_party/pico2seq/tuning/TuningScales.cpp
  src/third_party/pico2seq/scales/scales.cpp
)
target_include_directories(pico2seq_tuning PUBLIC src)

# ---------------------------------------------------------------- core
add_library(alembic_core STATIC
  src/core/arpeggiator.cpp
  src/core/engine.cpp
  src/core/intonation.cpp
  src/core/json.cpp
  src/core/midi_clip.cpp
  src/core/midi_clip_player.cpp
  src/core/midi_log.cpp
  src/core/midi_monitor.cpp
  src/core/midi_file.cpp
  src/core/midi_recorder.cpp
  src/core/module.cpp
  src/core/modules_filters.cpp
  src/core/modules_fx.cpp
  src/core/modules_mod.cpp
  src/core/modules_physical.cpp
  src/core/modules_sources.cpp
  src/core/patch.cpp
  src/core/patch_cable_route.cpp
  src/core/step_sequencer.cpp
  src/core/ump_text.cpp
  src/ci/ci_responder.cpp
  src/ci/ci_initiator.cpp
  src/host/instrument.cpp
  src/host/module_suggest.cpp
  src/host/patch_autolayout.cpp
  src/host/presets.cpp
  src/host/presets_library.cpp
  src/host/presets_dual.cpp
  src/host/presets_baroque.cpp
  src/host/presets_default.cpp
  src/host/presets_sequencer.cpp
  src/host/presets_multi.cpp
  src/host/presets_pico2seq.cpp
  src/host/presets_pressure.cpp
  src/host/presets_future_bass.cpp
  src/host/presets_dsp_recipes.cpp
  src/host/remote_devices.cpp
)
target_include_directories(alembic_core PUBLIC src)
target_link_libraries(alembic_core PUBLIC rpdspx86::rpdspx86 pico2seq_tuning Threads::Threads)
if(MSVC)
  # C4324: alignas padding in the lock-free queues (intended).
  target_compile_options(alembic_core PUBLIC /wd4324)
endif()

# Offline renderer: plays a preset or patch into a WAV; prints the module table.
add_executable(alembic-render src/cli/render_main.cpp)
target_link_libraries(alembic-render PRIVATE alembic_core)

# ---------------------------------------------------------------- tests
if(ALEMBIC_BUILD_TESTS)
  enable_testing()
  add_executable(alembic-tests
    tests/test_main.cpp
    tests/test_modules.cpp
    tests/test_fx_smoothing.cpp
    tests/test_filter_spans.cpp
    tests/test_modulation_spans.cpp
    tests/test_gate_modulation.cpp
    tests/test_engine.cpp
    tests/test_parts.cpp
    tests/test_ci.cpp
    tests/test_presets.cpp
    tests/test_layout.cpp
    tests/test_cable_route.cpp
    tests/test_threads.cpp
    tests/test_intonation.cpp
    tests/test_suggest.cpp
    tests/test_midi_clip.cpp
    tests/test_midi_file.cpp
    tests/test_midi_recorder.cpp
    tests/test_moog_ladder.cpp
    tests/test_midi_link.cpp
    tests/test_monitor.cpp
    tests/test_arpeggiator.cpp
    tests/test_sequencer.cpp
  )
  target_link_libraries(alembic-tests PRIVATE alembic_core)
  add_test(NAME alembic-tests COMMAND alembic-tests)

  if(ALEMBIC_MIDI2SOUND_DIR)
    # MIDI2Sound's own MIDI-CI initiator (CiAgent) against Alembic's responder,
    # in memory. Off Windows, small shims stand in for its Windows-only bits.
    # Both projects have a ci/sysex7.h, so MIDI2Sound's sources build in their
    # own target with only its include path, and the test sees Alembic's first.
    add_library(m2s_ci_initiator STATIC
      "${ALEMBIC_MIDI2SOUND_DIR}/src/ci/ci_agent.cpp"
      "${ALEMBIC_MIDI2SOUND_DIR}/src/common/json.cpp"
      "${ALEMBIC_MIDI2SOUND_DIR}/src/common/ump_text.cpp"
    )
    if(NOT WIN32)
      target_include_directories(m2s_ci_initiator BEFORE PRIVATE tests/interop/shim)
      target_compile_options(m2s_ci_initiator PRIVATE
        -include "${CMAKE_CURRENT_SOURCE_DIR}/tests/interop/shim/msvc_compat.h" -w)
    endif()
    target_include_directories(m2s_ci_initiator PUBLIC "${ALEMBIC_MIDI2SOUND_DIR}/src")
    target_link_libraries(m2s_ci_initiator PUBLIC Threads::Threads)

    add_executable(alembic-interop tests/interop/midi2sound_interop.cpp)
    target_include_directories(alembic-interop BEFORE PRIVATE src)
    if(NOT WIN32)
      target_include_directories(alembic-interop BEFORE PRIVATE tests/interop/shim)
    endif()
    target_link_libraries(alembic-interop PRIVATE alembic_core m2s_ci_initiator)
    add_test(NAME alembic-interop COMMAND alembic-interop)
  endif()

  if(ALEMBIC_LAUNCHPAD_DIR)
    # The Launchpad Pro MIDI 2.0 firmware's own MIDI-CI responder and Property
    # Exchange code, built for the host, against Alembic's Initiator.
    enable_language(C)
    set(_lp "${ALEMBIC_LAUNCHPAD_DIR}")
    add_library(lp_ci_firmware STATIC
      "${_lp}/src/midici/responder.cpp"
      "${_lp}/src/midici/initiator.cpp"
      "${_lp}/src/midici/pe_session.cpp"
      "${_lp}/src/midici/ci_pe.c"
      "${_lp}/src/midici/ci_json.c"
      "${_lp}/src/instrument/settings.c"
      "${_lp}/src/scales/scales.c"
      tests/interop/launchpad_shim.cpp
    )
    if(EXISTS "${_lp}/src/instrument/palette.c")
      target_sources(lp_ci_firmware PRIVATE "${_lp}/src/instrument/palette.c")
    endif()
    if(EXISTS "${_lp}/src/scales/tuning.c")
      # Firmware with intonation: its tuning maths, checked against Alembic's.
      target_sources(lp_ci_firmware PRIVATE "${_lp}/src/scales/tuning.c" "${_lp}/src/scales/tuning_data.c")
      target_compile_definitions(lp_ci_firmware PUBLIC LP_HAS_TUNING=1)
    endif()
    file(READ "${_lp}/src/instrument/settings.h" _lp_settings)
    string(FIND "${_lp_settings}" "upper_pressure_threshold" _lp_sides)
    if(NOT _lp_sides EQUAL -1)
      # Firmware with per-side play options: dual presets set both halves.
      target_compile_definitions(lp_ci_firmware PUBLIC LP_HAS_SIDES=1)
    endif()
    target_include_directories(lp_ci_firmware PUBLIC "${_lp}/include" "${_lp}/src" tests/interop)
    target_compile_definitions(lp_ci_firmware PUBLIC HOST_TEST)
    set_source_files_properties("${_lp}/src/midici/responder.cpp" "${_lp}/src/midici/pe_session.cpp"
      "${_lp}/src/midici/initiator.cpp"
      tests/interop/launchpad_shim.cpp
      PROPERTIES COMPILE_OPTIONS "-include;${_lp}/src/midici/vendor/sal_shim.h;-include;cstdint;-include;string")
    set_target_properties(lp_ci_firmware PROPERTIES C_STANDARD 99)
    add_executable(alembic-launchpad-interop tests/interop/launchpad_interop.cpp)
    target_link_libraries(alembic-launchpad-interop PRIVATE alembic_core lp_ci_firmware)
    add_test(NAME alembic-launchpad-interop COMMAND alembic-launchpad-interop)
  endif()
endif()

# ---------------------------------------------------------------- Windows app
if(WIN32 AND ALEMBIC_BUILD_APP)
  set(_have_wms OFF)
  set(_wms_inbox_api OFF)
  if(MSVC AND ALEMBIC_WMS)
    # Where the Windows.Devices.Midi2 metadata comes from, in order:
    #   1. ALEMBIC_MIDI2_WINMD, pointing straight at a Windows.Devices.Midi2.winmd,
    #      e.g. ref/native/Windows.Devices.Midi2.winmd from the Preview 15 NuGet
    #      package (0.99.107-preview.15) - the locked API Microsoft ships for
    #      developers to build against.
    #   2. That same NuGet package, if it sits in the per-user global packages
    #      folder (NUGET_PACKAGES or ~/.nuget/packages).
    #   3. The installed Desktop App SDK Runtime folder. Keep it usable for
    #      builds whose SDK directory still has only the legacy metadata.
    set(ALEMBIC_MIDI2_WINMD "" CACHE FILEPATH
        "Path to a Windows.Devices.Midi2.winmd (Preview 15 NuGet package); overrides the SDK folder search")
    set(ALEMBIC_MIDI2_SDK_DIR "C:/Program Files/Windows MIDI Services/Desktop App SDK Runtime"
        CACHE PATH "Folder containing Windows.Devices.Midi2.winmd or Microsoft.Windows.Devices.Midi2.winmd")
    set(_winmd "")
    if(ALEMBIC_MIDI2_WINMD)
      set(_midi2_namespace Windows.Devices.Midi2)
      set(_wms_inbox_api ON)
      set(_winmd "${ALEMBIC_MIDI2_WINMD}")
    else()
      foreach(_nuget_root IN ITEMS "$ENV{NUGET_PACKAGES}" "$ENV{USERPROFILE}/.nuget/packages")
        if(_nuget_root AND EXISTS "${_nuget_root}/windows.devices.midi2/0.99.107-preview.15/ref/native/Windows.Devices.Midi2.winmd")
          set(_midi2_namespace Windows.Devices.Midi2)
          set(_wms_inbox_api ON)
          set(_winmd "${_nuget_root}/windows.devices.midi2/0.99.107-preview.15/ref/native/Windows.Devices.Midi2.winmd")
          break()
        endif()
      endforeach()
    endif()
    if(NOT _winmd)
      if(EXISTS "${ALEMBIC_MIDI2_SDK_DIR}/Windows.Devices.Midi2.winmd")
        set(_midi2_namespace Windows.Devices.Midi2)
        set(_wms_inbox_api ON)
      else()
        set(_midi2_namespace Microsoft.Windows.Devices.Midi2)
      endif()
      set(_winmd "${ALEMBIC_MIDI2_SDK_DIR}/${_midi2_namespace}.winmd")
    endif()
    set(_sdk_ver "${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}")
    if(NOT _sdk_ver)
      set(_sdk_ver "${CMAKE_SYSTEM_VERSION}")
    endif()
    get_filename_component(_kits_root
      "[HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows Kits\\Installed Roots;KitsRoot10]" ABSOLUTE)
    find_program(ALEMBIC_CPPWINRT_EXE cppwinrt
      HINTS "${_kits_root}/bin/${_sdk_ver}/x64"
            "C:/Program Files (x86)/Windows Kits/10/bin/${_sdk_ver}/x64"
            "C:/Program Files (x86)/Windows Kits/10/bin/10.0.26100.0/x64"
      NO_DEFAULT_PATH)
    set(_cppwinrt_out "${CMAKE_BINARY_DIR}/cppwinrt")
    if(EXISTS "${_winmd}" AND ALEMBIC_CPPWINRT_EXE)
      set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_winmd}")
      set(_marker "${_cppwinrt_out}/winrt/${_midi2_namespace}.h")
      if(NOT EXISTS "${_marker}" OR "${_winmd}" IS_NEWER_THAN "${_marker}")
        message(STATUS "Alembic: generating the C++/WinRT projection for Windows MIDI Services")
        execute_process(
          COMMAND "${ALEMBIC_CPPWINRT_EXE}" -input "${_winmd}" -reference sdk -output "${_cppwinrt_out}"
          RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
        if(NOT _rc EQUAL 0)
          message(WARNING "Alembic: cppwinrt failed (${_rc}): ${_out} ${_err}")
        endif()
      endif()
      if(EXISTS "${_marker}")
        set(_have_wms ON)
      endif()
    endif()
  endif()
  if(_have_wms)
    message(STATUS "Alembic: Windows MIDI Services backend ENABLED (${_midi2_namespace})")
  else()
    message(STATUS "Alembic: Windows MIDI Services SDK not found or not MSVC - WinMM only")
  endif()

  add_executable(Alembic WIN32
    src/win/main.cpp
    src/win/app_window.cpp
    src/win/front_panel.cpp
    src/win/mixer.cpp
    src/win/monitor_view.cpp
    src/win/presets_page.cpp
    src/win/sequencer_view.cpp
    src/win/ui.cpp
    src/win/gfx.cpp
    src/win/audio_out.cpp
    src/win/midi_io.cpp
    src/win/midi_winmm.cpp
    src/win/midi_wms.cpp
  )
  target_link_libraries(Alembic PRIVATE alembic_core
    d2d1 dwrite avrt winmm ole32 uuid dwmapi windowscodecs shell32)
  if(_have_wms)
    target_include_directories(Alembic BEFORE PRIVATE "${_cppwinrt_out}")
    target_compile_definitions(Alembic PRIVATE ALEMBIC_HAVE_WMS=1 ALEMBIC_WMS_INBOX_API=$<BOOL:${_wms_inbox_api}>)
    target_link_libraries(Alembic PRIVATE windowsapp)
  else()
    target_compile_definitions(Alembic PRIVATE ALEMBIC_HAVE_WMS=0)
  endif()
  # On a PC where the Windows.Devices.Midi2 API is not registered in-box yet,
  # the app-local Windows.Devices.Midi2.dll from the NuGet package
  # (runtimes/win-x64/native) has to sit next to Alembic.exe. Point this at
  # that DLL to copy it in after the build. Empty (the default) changes
  # nothing: the build then relies on the in-box API or on an installed
  # Desktop App SDK Runtime.
  set(ALEMBIC_MIDI2_RUNTIME_DLL "" CACHE FILEPATH
      "Path to an app-local Windows.Devices.Midi2.dll to copy next to Alembic.exe after the build")
  if(ALEMBIC_MIDI2_RUNTIME_DLL AND EXISTS "${ALEMBIC_MIDI2_RUNTIME_DLL}")
    add_custom_command(TARGET Alembic POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
              "${ALEMBIC_MIDI2_RUNTIME_DLL}" "$<TARGET_FILE_DIR:Alembic>"
      COMMENT "Copying the app-local Windows.Devices.Midi2.dll next to Alembic.exe")
  endif()
  if(MSVC)
    target_compile_options(Alembic PRIVATE /bigobj)
    set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT Alembic)
  elseif(MINGW)
    target_link_options(Alembic PRIVATE -municode -static)
  endif()
endif()
