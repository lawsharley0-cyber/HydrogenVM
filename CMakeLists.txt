cmake_minimum_required(VERSION 3.20)
project(HydrogenVM CXX)
enable_testing()

if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  message(FATAL_ERROR "HydrogenVM requires Clang or GCC.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

file(GLOB_RECURSE HVM_RUNTIME_SOURCES CONFIGURE_DEPENDS src/runtime/*.cpp)
add_library(hvm_core STATIC
  src/core/memory/GuestArena.cpp
  src/core/cpu/Engine.cpp
  src/core/cpu/BlockCache.cpp
  src/core/cpu/QuickSave.cpp
  src/core/cpu/DecodeArm.cpp
  src/core/cpu/DecodeThumb.cpp
  src/core/cpu/DecodeVfpNeon.cpp
  src/core/cpu/DecodeNeon.cpp
  src/loader/ElfLoader.cpp
  src/loader/MachO.cpp
  src/loader/Zip.cpp
  src/loader/Apk.cpp
  src/loader/Plist.cpp
  src/loader/AppBundle.cpp
  src/loader/AndroidEngine.cpp
  src/loader/AndroidSystem.cpp
  src/loader/Languages.cpp
  src/selftest/SelfTest.cpp
  ${HVM_RUNTIME_SOURCES}
)
target_include_directories(hvm_core PUBLIC src)
execute_process(COMMAND git rev-parse HEAD WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  OUTPUT_VARIABLE HVM_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
# Only the two files that record the revision see it. As a definition of the whole library, every
# commit changed every compile command and rebuilt all of it.
set_source_files_properties(src/core/cpu/BlockCache.cpp src/runtime/Process.cpp
  PROPERTIES COMPILE_DEFINITIONS "HVM_COMMIT=\"${HVM_COMMIT}\"")
find_package(ZLIB REQUIRED)
find_package(Threads REQUIRED)
find_package(SQLite3 REQUIRED)
target_link_libraries(hvm_core PUBLIC ZLIB::ZLIB SQLite::SQLite3 Threads::Threads)
# Codecs and ciphers come from host libraries: AudioToolbox and CommonCrypto on
# Apple hosts; FFmpeg (M4A) and OpenSSL (CCCrypt) elsewhere, both optional.
if(APPLE)
  enable_language(OBJCXX)
  target_sources(hvm_core PRIVATE src/runtime/foundation/HostPredicateRegexApple.mm src/runtime/android/dex/CoreRegexApple.mm)
  set_source_files_properties(src/runtime/foundation/HostPredicateRegexApple.mm src/runtime/android/dex/CoreRegexApple.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  target_link_libraries(hvm_core PUBLIC "-framework Foundation" "-framework CoreFoundation")
  target_link_libraries(hvm_core PUBLIC "-framework AudioToolbox")
  target_link_libraries(hvm_core PUBLIC "-framework Security")   # SecCertificate / SecKey / SecTrust
  target_link_libraries(hvm_core PUBLIC iconv)   # iconv lives in libiconv on Apple
else()
  find_package(ICU REQUIRED COMPONENTS uc i18n)
  target_link_libraries(hvm_core PUBLIC ICU::uc ICU::i18n)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(FFMPEG QUIET IMPORTED_TARGET libavformat libavcodec libavutil)
    if(FFMPEG_FOUND)
      set_source_files_properties(src/runtime/audio/HostDecode.cpp PROPERTIES COMPILE_DEFINITIONS HVM_HAVE_FFMPEG=1)
      target_link_libraries(hvm_core PUBLIC PkgConfig::FFMPEG)
    endif()
  endif()
  find_package(OpenSSL 3)
  if(OpenSSL_FOUND)
    target_link_libraries(hvm_core PUBLIC OpenSSL::SSL OpenSSL::Crypto)   # SSL: the TLS bridge (libc/TlsBridgeOpenSSL.cpp)
    target_compile_definitions(hvm_core PUBLIC HVM_HAVE_OPENSSL=1)
  else()
    message(STATUS "OpenSSL 3 not found: CCCrypt will report kCCUnimplemented")
  endif()
endif()
# -ffp-contract=off: guest VMLA/VMLS are unfused; never let the host compiler fuse them.
target_compile_options(hvm_core PRIVATE -Wall -Wextra -Wno-unused-parameter -foptimize-sibling-calls -fno-strict-aliasing -ffp-contract=off)

add_executable(hvm_cpudiff tests/runner/CpuDiff.cpp)
target_link_libraries(hvm_cpudiff PRIVATE hvm_core)
add_executable(hvm_tests tests/runner/TestRunner.cpp tests/runner/HostFaultTests.cpp tests/runner/ThreadProgressTests.cpp tests/runner/GuestCallBoundaryTests.cpp tests/runner/MsgSendTests.cpp tests/runner/GuestSortTests.cpp tests/runner/BlockCacheTests.cpp tests/runner/QuickSaveTests.cpp tests/runner/PageProtectionTests.cpp tests/runner/SuspendTests.cpp tests/runner/LibcExtraTests.cpp tests/runner/FolderLockTests.cpp tests/runner/ThreadLifetimeTests.cpp tests/runner/ArenaPoolTests.cpp tests/runner/PlayerSettingsTests.cpp tests/runner/TrophyTests.cpp tests/runner/PictureTests.cpp tests/runner/FinishTests.cpp tests/runner/SpeedTests.cpp tests/runner/NumberTests.cpp tests/runner/NumberRuleTests.cpp tests/runner/PlayEffectTests.cpp tests/runner/LargerPictureTests.cpp tests/runner/PhoneReportTests.cpp tests/runner/ArtFileTests.cpp tests/runner/MuseumTests.cpp tests/runner/PopoverTests.cpp tests/host/minimp3_hwcap_test.cpp)
add_executable(hvm_host_fault_tests tests/runner/HostFaultTests.cpp)
target_link_libraries(hvm_host_fault_tests PRIVATE hvm_core)
add_executable(hvm_thread_progress_tests tests/runner/ThreadProgressTests.cpp)
target_link_libraries(hvm_thread_progress_tests PRIVATE hvm_core)
add_executable(hvm_guest_call_boundary_tests tests/runner/GuestCallBoundaryTests.cpp)
target_link_libraries(hvm_guest_call_boundary_tests PRIVATE hvm_core)
add_executable(hvm_thread_lifetime_tests tests/runner/ThreadLifetimeTests.cpp)
target_link_libraries(hvm_thread_lifetime_tests PRIVATE hvm_core)
target_sources(hvm_tests PRIVATE tests/runner/NSStringSearchTests.cpp tests/runner/LegacyGlyphTests.cpp tests/runner/PositionalFormatTests.cpp tests/runner/LegacyAnimationTests.cpp)
target_compile_definitions(hvm_tests PRIVATE HVM_CANABALT_CASES_NO_MAIN MINIMP3_HWCAP_NO_MAIN HVM_HOST_FAULT_NO_MAIN HVM_THREAD_PROGRESS_NO_MAIN HVM_GUEST_CALL_BOUNDARY_NO_MAIN HVM_THREAD_LIFETIME_NO_MAIN HVM_ARENA_POOL_NO_MAIN)
target_link_libraries(hvm_tests PRIVATE hvm_core)
target_sources(hvm_tests PRIVATE tests/runner/CompatProfileTests.cpp)
add_executable(hvm_compat_profile_tests tests/runner/CompatProfileTests.cpp)
target_compile_definitions(hvm_compat_profile_tests PRIVATE HVM_COMPAT_PROFILE_MAIN)
target_link_libraries(hvm_compat_profile_tests PRIVATE hvm_core)

target_sources(hvm_tests PRIVATE tests/runner/IOSConformanceTests.cpp)
add_executable(hvm_ios_conformance_tests tests/runner/IOSConformanceTests.cpp)
target_compile_definitions(hvm_ios_conformance_tests PRIVATE HVM_IOS_CONFORMANCE_MAIN)
target_link_libraries(hvm_ios_conformance_tests PRIVATE hvm_core)

# GNU-style linker wrapping keeps host thread failure injection in the test binary.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_executable(hvm_thread_launch_tests tests/runner/ThreadLaunchTests.cpp)
  target_link_libraries(hvm_thread_launch_tests PRIVATE hvm_core)
  target_link_options(hvm_thread_launch_tests PRIVATE "-Wl,--wrap=pthread_create")
  add_test(NAME hvm_thread_launch_tests COMMAND hvm_thread_launch_tests)
  set_tests_properties(hvm_thread_launch_tests PROPERTIES TIMEOUT 30)
endif()

add_executable(hvm_gl_lifetime_tests tests/runner/HostGLLifetimeTests.cpp)
target_link_libraries(hvm_gl_lifetime_tests PRIVATE hvm_core)
add_executable(hvm_app_bundle_tests tests/loader/AppBundleImportTests.cpp)
target_link_libraries(hvm_app_bundle_tests PRIVATE hvm_core)

add_executable(hvm_decodecheck tests/runner/DecodeCheck.cpp)
target_link_libraries(hvm_decodecheck PRIVATE hvm_core)

add_executable(hvm_heap_tests tests/runner/HeapTests.cpp)
add_executable(hvm_geometry_dict_tests tests/runner/GeometryDictionaryTests.cpp)
target_link_libraries(hvm_geometry_dict_tests PRIVATE hvm_core)
add_test(NAME hvm_geometry_dict_tests COMMAND hvm_geometry_dict_tests)
add_executable(hvm_shader_source_tests tests/runner/ShaderSourceTests.cpp)
target_link_libraries(hvm_shader_source_tests PRIVATE hvm_core)
add_test(NAME hvm_shader_source_tests COMMAND hvm_shader_source_tests)
add_executable(hvm_window_layout_tests tests/runner/WindowLayoutTests.cpp)
target_link_libraries(hvm_window_layout_tests PRIVATE hvm_core)
add_test(NAME hvm_window_layout_tests COMMAND hvm_window_layout_tests)
add_executable(hvm_gamekit_coding_tests tests/runner/GameKitCodingTests.cpp)
target_link_libraries(hvm_gamekit_coding_tests PRIVATE hvm_core)
add_test(NAME hvm_gamekit_coding_tests COMMAND hvm_gamekit_coding_tests)
add_executable(hvm_kvc_struct_tests tests/runner/KvcStructTests.cpp)
target_link_libraries(hvm_kvc_struct_tests PRIVATE hvm_core)
add_test(NAME hvm_kvc_struct_tests COMMAND hvm_kvc_struct_tests)
add_executable(hvm_media_time_tests tests/runner/MediaTimeTests.cpp)
target_link_libraries(hvm_media_time_tests PRIVATE hvm_core)
add_test(NAME hvm_media_time_tests COMMAND hvm_media_time_tests)
add_executable(hvm_raster_rotation_tests tests/runner/RasterRotationTests.cpp)
target_link_libraries(hvm_raster_rotation_tests PRIVATE hvm_core)
add_test(NAME hvm_raster_rotation_tests COMMAND hvm_raster_rotation_tests)
target_link_libraries(hvm_heap_tests PRIVATE hvm_core)

add_executable(hvm_memory_tests tests/runner/MemoryDiagnosticsTests.cpp)
target_link_libraries(hvm_memory_tests PRIVATE hvm_core)

add_executable(hvm_arena_pool_tests tests/runner/ArenaPoolTests.cpp)
target_link_libraries(hvm_arena_pool_tests PRIVATE hvm_core)

add_executable(hvm_support_tests tests/runner/SupportTests.cpp)
target_link_libraries(hvm_support_tests PRIVATE hvm_core)
add_executable(hvm_string_search_tests tests/runner/NSStringSearchTests.cpp)
target_link_libraries(hvm_string_search_tests PRIVATE hvm_core)
add_test(NAME hvm_string_search_tests COMMAND hvm_string_search_tests)
add_executable(hvm_legacy_glyph_tests tests/runner/LegacyGlyphTests.cpp)
target_link_libraries(hvm_legacy_glyph_tests PRIVATE hvm_core)
add_test(NAME hvm_legacy_glyph_tests COMMAND hvm_legacy_glyph_tests)
add_executable(hvm_legacy_animation_tests tests/runner/LegacyAnimationTests.cpp)
target_link_libraries(hvm_legacy_animation_tests PRIVATE hvm_core)
add_test(NAME hvm_legacy_animation_tests COMMAND hvm_legacy_animation_tests)
add_executable(hvm_positional_format_tests tests/runner/PositionalFormatTests.cpp)
target_link_libraries(hvm_positional_format_tests PRIVATE hvm_core)
add_test(NAME hvm_positional_format_tests COMMAND hvm_positional_format_tests)

add_executable(hvm_entry_tests tests/runner/EntryObserverTests.cpp)
target_link_libraries(hvm_entry_tests PRIVATE hvm_core)
add_executable(hvm_clash_tests tests/runner/ClashOfflineTests.cpp)
target_link_libraries(hvm_clash_tests PRIVATE hvm_core)
add_executable(hvm_clash_state_tests tests/runner/ClashStateTests.cpp)
target_link_libraries(hvm_clash_state_tests PRIVATE hvm_core)
add_executable(hvm_village_tests tests/runner/VillageOfflineTests.cpp)
target_link_libraries(hvm_village_tests PRIVATE hvm_core)

add_executable(hvm_machodump tests/runner/MachODump.cpp)
target_link_libraries(hvm_machodump PRIVATE hvm_core)

add_executable(hvm tests/runner/HvmCli.cpp tests/runner/HvmRun.cpp)
target_link_libraries(hvm PRIVATE hvm_core)

add_executable(hvm_bench tests/runner/Bench.cpp)
target_link_libraries(hvm_bench PRIVATE hvm_core)

add_executable(hvm_msgsend_bench tests/runner/MsgSendBench.cpp)
target_link_libraries(hvm_msgsend_bench PRIVATE hvm_core)
