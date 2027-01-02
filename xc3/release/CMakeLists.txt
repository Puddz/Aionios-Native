# SPDX-License-Identifier: GPL-3.0-or-later
# The release split: xc3_rt.dll holds the runtime and the boot code, and the player's exe is only a stub linked
# against the libraries lifted from their own dump. Upstream builds it the same way (game-build/fefw/CMakeLists.txt
# with FEFW_RT_DLL=ON); the point is that the exe can then be built by Zig with no MSVC and no Windows SDK.
#
#   pwsh tools\build\build-release.ps1          # configure + build the DLL, compile the lift, link the exe
#
# Nothing here is derived from the game: the DLL is our own code plus the runtime, and the lifted libraries are
# imported from the work folder by the build script, never by this project.
cmake_minimum_required(VERSION 3.25)
project(xc3_rt CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Static MSVC runtime (/MT); the Linux target uses the system C/C++ runtime linked statically by clang where possible.
if(WIN32 AND NOT DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

get_filename_component(XC3_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
# The build stamp the runtime logs (xc3/src/xc3_boot.cpp): the nearest tag plus the commit, so a player's log says
# which build ran. Outside a git checkout (a source tarball) it says "unknown" rather than a stale literal.
if(NOT DEFINED XC2_BUILD_STAMP)
    execute_process(COMMAND git -C "${XC3_ROOT}" describe --tags --always --dirty
                    OUTPUT_VARIABLE XC2_BUILD_STAMP OUTPUT_STRIP_TRAILING_WHITESPACE
                    ERROR_QUIET RESULT_VARIABLE _stamp_rc)
    if(_stamp_rc OR NOT XC2_BUILD_STAMP)
        set(XC2_BUILD_STAMP "unknown")
    endif()
endif()
message(STATUS "xc3 build stamp: ${XC2_BUILD_STAMP}")
set(FEFW "${XC3_ROOT}/third_party/fefw-recomp")
# The headers of the pinned third-party libraries live in the runtime's own build tree (FetchContent).
set(GFX "${FEFW}/build/runtime-gfx")

# A released DLL must not carry the builder's folders: __FILE__ (log and assert messages) and debug info would otherwise
# hold the checkout's and the build tree's absolute paths. Set before add_subdirectory so the runtime gets it too.
# Both slash forms, because CMake hands some sources over with '/' and the generated ones with '\'.
foreach(_dir "${XC3_ROOT}" "${CMAKE_BINARY_DIR}" "$ENV{USERPROFILE}" "$ENV{HOME}")
    if(_dir)
        file(TO_CMAKE_PATH "${_dir}" _fwd)
        file(TO_NATIVE_PATH "${_dir}" _back)
        if(WIN32)
            add_compile_options("/clang:-ffile-prefix-map=${_fwd}=." "/clang:-ffile-prefix-map=${_back}=.")
        else()
            add_compile_options("-ffile-prefix-map=${_fwd}=." "-ffile-prefix-map=${_back}=.")
        endif()
    endif()
endforeach()

# Link-time optimisation (ThinLTO through lld-link). The replay of the game's command lists is thousands of calls a frame into
# small helpers that live in other translation units (texture and pool lookups); only the linker can inline those. Measured at
# the bench place of tools/tests/render_bench.py: 0.2 ms less on the render thread per frame. -DXC3_LTO=OFF for a faster link.
option(XC3_LTO "Build xc3_rt.dll with link-time optimisation" ON)
if(XC3_LTO)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
endif()
# Profile-guided optimisation (docs/BUILD.md "Profile-guided build"). The replay is branchy code with no single hot spot;
# with the profile of a run in the field the compiler lays it out for the branches that are taken: 0.4 ms less per frame.
#   -DXC3_PGO=auto       (default) use xc3/release/pgo/xc3_rt.profdata when this compiler can read it, else build without
#   -DXC3_PGO=use        the same, but fail when the profile cannot be used
#   -DXC3_PGO=generate   an instrumented DLL; a run of it writes the .profraw that LLVM_PROFILE_FILE names
#   -DXC3_PGO=off        no profile
# The profile holds execution counts of this project's own functions, nothing of the game. A profile written by a newer
# LLVM cannot be read by an older one: pgo/xc3_rt.profdata.llvm holds the major version of the one that wrote it.
# Windows and Linux compile other branches and name their functions in other ways, so each has a profile of its own.
if(WIN32)
    set(_pgo_file "xc3_rt.profdata")
else()
    set(_pgo_file "xc3_rt.linux.profdata")
endif()
set(XC3_PGO "auto" CACHE STRING "Profile-guided optimisation of xc3_rt: auto, use, generate or off")
set(XC3_PGO_PROFILE "${CMAKE_CURRENT_SOURCE_DIR}/pgo/${_pgo_file}" CACHE FILEPATH "The merged profile XC3_PGO=use reads")
set(_pgo_use OFF)
if(XC3_PGO STREQUAL "use" OR XC3_PGO STREQUAL "auto")
    set(_pgo_why "")
    if(NOT EXISTS "${XC3_PGO_PROFILE}")
        set(_pgo_why "there is no profile at ${XC3_PGO_PROFILE}")
    elseif(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        set(_pgo_why "the compiler is not Clang")
    elseif(EXISTS "${XC3_PGO_PROFILE}.llvm")
        file(STRINGS "${XC3_PGO_PROFILE}.llvm" _pgo_llvm LIMIT_COUNT 1)
        if(CMAKE_CXX_COMPILER_VERSION VERSION_LESS "${_pgo_llvm}")
            set(_pgo_why "the profile was written by LLVM ${_pgo_llvm}, this is ${CMAKE_CXX_COMPILER_VERSION}")
        endif()
    endif()
    if(NOT _pgo_why)
        set(_pgo_use ON)
    elseif(XC3_PGO STREQUAL "use")
        message(FATAL_ERROR "XC3_PGO=use, but ${_pgo_why}")
    else()
        message(STATUS "xc3 PGO: off (${_pgo_why})")
    endif()
endif()
# A profile names a static function "<source file>;<function>". With the full path that is the builder's folder, in a
# file that is checked in, and a checkout elsewhere would not find its functions. The file's own name is enough.
if(XC3_PGO STREQUAL "generate" OR _pgo_use)
    if(WIN32)
        add_compile_options(/clang:-mllvm /clang:-static-func-full-module-prefix=false)
    else()
        add_compile_options(-mllvm -static-func-full-module-prefix=false)
    endif()
endif()
if(XC3_PGO STREQUAL "generate")
    add_compile_definitions(XC3_PGO_GENERATE)      # xc3_boot.cpp then writes the profile every ten seconds
    if(WIN32)
        execute_process(COMMAND "${CMAKE_CXX_COMPILER}" /clang:-print-resource-dir OUTPUT_VARIABLE _clang_res OUTPUT_STRIP_TRAILING_WHITESPACE)
        add_compile_options(/clang:-fprofile-generate)
        link_directories("${_clang_res}/lib/windows")
        link_libraries(clang_rt.profile-x86_64.lib)
    else()
        add_compile_options(-fprofile-generate)
        add_link_options(-fprofile-generate)
    endif()
    message(STATUS "xc3 PGO: instrumented build")
elseif(_pgo_use)
    # Ninja does not know that an object depends on the profile, and objects made with two profiles do not link. A copy named after its
    # content gives every object a new command line when the profile changes.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${XC3_PGO_PROFILE}")
    file(SHA256 "${XC3_PGO_PROFILE}" _pgo_id)
    string(SUBSTRING "${_pgo_id}" 0 12 _pgo_id)
    set(_pgo_fwd "${CMAKE_BINARY_DIR}/xc3_rt-${_pgo_id}.profdata")
    configure_file("${XC3_PGO_PROFILE}" "${_pgo_fwd}" COPYONLY)
    # A function changed since the profile was made is compiled without one; that is not worth a warning per function.
    if(WIN32)
        add_compile_options("/clang:-fprofile-use=${_pgo_fwd}" -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date -Wno-backend-plugin)
    else()
        add_compile_options("-fprofile-use=${_pgo_fwd}" -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date -Wno-backend-plugin)
    endif()
    message(STATUS "xc3 PGO: optimising with ${XC3_PGO_PROFILE}")
endif()

set(NXRT_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(NXRT_BUILD_GFX ON CACHE BOOL "" FORCE)
set(NXRT_BUILD_GAMES ON CACHE BOOL "" FORCE)
# The one game module this project boots: runtime/games/xc3ns2.
set(NXRT_GAMES "xc3ns2" CACHE STRING "" FORCE)
set(NXRT_TEST_GAME "xc3ns2" CACHE STRING "" FORCE)
set(NXRT_RECOMP_INCLUDE "${FEFW}/recomp/include" CACHE PATH "")

# libvorbis (BSD-3): the movie player's sound (movie::AudioDecoder). The detection lives in the runtime's own
# runtime/cmake/media_deps.cmake and nowhere else, so every tree that builds the runtime - this release project and the
# bare development tree the tests use - gets the same answer from the same code. Set VCPKG_ROOT, or pass
# -DNXRT_VORBIS_ROOT=<vcpkg>/installed/x64-windows-static. Do not add a literal install path here: a hardcoded one used
# to live in this file and was the only reason the release DLL had libvorbis while the development tree did not.
add_subdirectory("${FEFW}/runtime" runtime)

# A Linux runtime whose SDL3 was configured without libudev or libusb has no HIDAPI backend at all: controllers
# (Steam Controller, DualSense, Switch Pro, ...) are then never enumerated and the game sits on its first screen.
if(NOT WIN32 AND NOT HAVE_LIBUDEV_HEADER AND NOT HAVE_LIBUSB_H)
    message(FATAL_ERROR
        "SDL3 has neither libudev nor libusb headers: gamepads would not be discovered on Linux.\n"
        "  Install libudev-dev and libusb-1.0-0-dev (see docs/ENVIRONMENT.md, Linux host packages) and configure again.")
endif()

# A release runtime without libvorbis is not a silent-sound problem: the film's audio track never advances, never
# reports end of stream, and the player's AllTracksEndOfStream therefore never completes - the scene forces its
# hand-back 35 s later and the second cutscene of a pair looks frozen. Refuse to build one by accident; the CI's
# no-vorbis variant asks for it explicitly.
if(NOT NXRT_VORBIS_LIB AND NOT NXRT_ALLOW_NO_VORBIS)
    message(FATAL_ERROR
        "libvorbis was not found, so a film's audio track would never report end of stream.\n"
        "  Set VCPKG_ROOT, or pass -DNXRT_VORBIS_ROOT=<vcpkg>/installed/x64-windows-static.\n"
        "  A runtime built without it still draws the picture, but the second cutscene of a pair freezes for 35 s.\n"
        "  Pass -DNXRT_ALLOW_NO_VORBIS=ON only for a deliberately silent build (tests).")
endif()
message(STATUS "nxrt: libvorbis ${NXRT_VORBIS_LIB} (movie audio)")

add_library(xc3_rt SHARED
    "${XC3_ROOT}/xc3/src/xc3_boot.cpp"
    "${XC3_ROOT}/xc3/src/xc3_vault.cpp"
    "${XC3_ROOT}/xc3/src/xc3_grass.cpp"
    "${XC3_ROOT}/xc3/src/xc3_cheats.cpp"
    "${XC3_ROOT}/xc3/src/xc3_move_speed.cpp"
    "${XC3_ROOT}/xc3/src/xc3_rewards.cpp"
    "${XC3_ROOT}/xc3/src/xc3_leader.cpp"
    "${XC3_ROOT}/xc3/src/xc3_tactics.cpp"
    "${XC3_ROOT}/xc3/src/xc3_pairs_panel.cpp"
    "${XC3_ROOT}/xc3/src/xc3_theater.cpp"
    "${XC3_ROOT}/xc3/src/xc3_film.cpp"
    "${XC3_ROOT}/xc3/src/xc3_chain_speed.cpp"
    "${XC3_ROOT}/xc3/src/xc3_vault_walk.cpp"
    "${XC3_ROOT}/xc3/src/xc3_shapes.cpp"
    "${XC3_ROOT}/xc3/src/xc3_quit_menu.cpp"
    "${XC3_ROOT}/xc3/src/xc3_camera.cpp"
    "${XC3_ROOT}/xc3/src/xc3_face.cpp"
    "${XC3_ROOT}/xc3/src/xc3_nav_line.cpp"
    "${XC3_ROOT}/xc3/src/xc3_far_animation.cpp"
    "${XC3_ROOT}/xc3/src/xc3_shortcuts.cpp"
    "${XC3_ROOT}/xc3/src/xc3_mark_checked.cpp"
    "${XC3_ROOT}/xc3/src/xc3_hud.cpp"
    "${XC3_ROOT}/xc3/src/xc3_hud_menus.cpp"
    "${XC3_ROOT}/xc3/src/xc3_release_delay.cpp"
    "${XC3_ROOT}/xc3/src/xc3_ether.cpp"
    "${XC3_ROOT}/xc3/src/xc3_music.cpp"
    "${XC3_ROOT}/xc3/src/xc3_combat_buttons.cpp"
    "${XC3_ROOT}/xc3/src/xc3_confirm_a.cpp"
    "${XC3_ROOT}/xc3/src/xc3_save_date.cpp"
    "${XC3_ROOT}/xc3/src/x2_opus301.cpp"
    "${XC3_ROOT}/xc3/src/x2_audio301.cpp")
if(WIN32)
    target_sources(xc3_rt PRIVATE src/xc3_rt.def)
endif()
target_include_directories(xc3_rt PRIVATE
    "${NXRT_RECOMP_INCLUDE}"
    "${FEFW}/runtime/include"
    "${FEFW}/runtime/games"
    # play_types.h (the binding engine's vocabulary) lives beside the play sources, not in include/: xc3_boot.cpp
    # registers the game's factory bindings, so it needs this one directory.
    "${FEFW}/runtime/src/gfx/play"
    "${GFX}/_deps/volk-src"
    "${GFX}/_deps/vulkan_headers-src/include"
    "${GFX}/_deps/vma-src/include"
    "${GFX}/_deps/sdl3-src/include"
    # Linux builds fetch the pinned sources into the configured build tree instead of the Windows dev tree.
    "${CMAKE_BINARY_DIR}/_deps/volk-src"
    "${CMAKE_BINARY_DIR}/_deps/vulkan_headers-src/include"
    "${CMAKE_BINARY_DIR}/_deps/vma-src/include"
    "${CMAKE_BINARY_DIR}/_deps/sdl3-src/include")
target_compile_definitions(xc3_rt PRIVATE XC2_RT_DLL=1 XC2_MODULES_7=1 XC2_BUILD_STAMP="${XC2_BUILD_STAMP}")
# libvorbis reaches the DLL through nxrt: runtime/cmake/media_deps.cmake links it PUBLIC, and nxrt is linked below.

target_link_libraries(xc3_rt PRIVATE nxrt_game_xc3ns2_core nxrt_gfx nxrt)
if(WIN32)
    target_link_libraries(xc3_rt PRIVATE
        kernel32 user32 gdi32 winmm imm32 ole32 oleaut32 version uuid advapi32 setupapi shell32 dinput8 psapi)
endif()
# /PDBALTPATH:%_PDB% records only the PDB's file name in the DLL, not the build folder it was written to.
# /HIGHENTROPYVA:NO keeps the guest ranges at 0x71_0000_0000 free, which is what the runtime needs to map the game's
# address space.
if(WIN32)
    target_link_options(xc3_rt PRIVATE /HIGHENTROPYVA:NO /DEBUG "/PDB:${CMAKE_CURRENT_BINARY_DIR}/xc3_rt.pdb" "/PDBALTPATH:%_PDB%" "/MAP:${CMAKE_CURRENT_BINARY_DIR}/xc3_rt.map")
else()
    # The def file's exported symbols force their archive members into the link on Windows; the version script alone
    # does not, so each exported entry point is named as an undefined root here.
    set(_xc3_exports
        xc3_rt_main xc3_rt_build_stamp xc3_rt_set_modules call_indirect host_import guest_trap guest_unimpl guest_svc guest_mrs guest_msr
        nx_site_inline nx_site_midhook nx_hook_entry stx_diag nx_catch_call xc3_rt_buffer_write_hint)
    set(_xc3_export_flags "")
    foreach(_sym IN LISTS _xc3_exports)
        list(APPEND _xc3_export_flags "-Wl,--undefined=${_sym}")
    endforeach()
    # Static C++/GCC runtime when the compiler can find those archives (Ubuntu/Debian toolchains ship them),
    # so the shipped runtime does not depend on the host's libstdc++ version; development toolchains without
    # the static archive fall back to the shared library.
    option(XC3_STATIC_CXX "Link libstdc++/libgcc statically into libxc3_rt.so when the archives exist" ON)
    execute_process(COMMAND "${CMAKE_CXX_COMPILER}" -print-file-name=libstdc++.a
                    OUTPUT_VARIABLE _cxx_static OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(XC3_STATIC_CXX AND _cxx_static AND EXISTS "${_cxx_static}")
        list(APPEND _xc3_export_flags "-static-libstdc++" "-static-libgcc")
    endif()
    target_link_options(xc3_rt PRIVATE
        "-Wl,-soname,libxc3_rt.so"
        "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/src/xc3_rt_linux.map"
        "-Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/xc3_rt.map"
        "-Wl,-rpath,$ORIGIN"
        ${_xc3_export_flags})
endif()
# A local diagnostic build (not shipped): keep a PDB so a freeze dump's xc3_rt.dll+0x... frames can be named with llvm-pdbutil.
# A freeze report alone says which host function a stuck thread is in, which is otherwise guesswork.
option(NXRT_DLL_SYMBOLS "Link xc3_rt.dll with a PDB for the crash dump's offsets" OFF)
if(NXRT_DLL_SYMBOLS AND WIN32)
    target_link_options(xc3_rt PRIVATE /DEBUG "/PDB:${CMAKE_CURRENT_BINARY_DIR}/xc3_rt.pdb")
endif()
