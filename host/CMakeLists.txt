# MergeShip2 host: libultraship.dll (from the libultraship fork, branch mergeship2) and mergeship.exe,
# which loads soh.dll (Shipwright, -DMERGESHIP_HOSTED=ON) and 2ship.dll (2ship2harkinian, same option)
# into one process and one window. Built by tools/build_host.ps1; see
# Shipwright/mergeship2/docs/HOST_DESIGN.md.
#
# The three trees (this one, SoH's and 2Ship's) are separate CMake builds because their target names
# collide. Each game tree compiles libultraship again from its own submodule checkout (same commit, checked
# by build_host.ps1) for its import library and headers; the DLL that ships is this tree's, and the
# engines refuse to run against a DLL whose LUS_GetAbiId() differs from what they were built against.
cmake_minimum_required(VERSION 3.26.0 FATAL_ERROR)

if(NOT ANDROID_ABI) # (Android's toolchain sets it to the API level)
    set(CMAKE_SYSTEM_VERSION 10.0 CACHE STRING "" FORCE)
endif()
set(CMAKE_CXX_STANDARD 20 CACHE STRING "The C++ standard to use")
set(CMAKE_C_STANDARD 11)

if(NOT CMAKE_VS_PLATFORM_NAME)
    set(CMAKE_VS_PLATFORM_NAME "x64")
endif()

project(mergeship LANGUAGES C CXX)

################################################################################
# Android (android/build_android.ps1): libultraship.so and libmain.so, which SDL's Java activity loads and which
# loads libsoh.so and lib2ship.so (main_android.cpp). The dependencies come from android/deps' prefix.
################################################################################
if(ANDROID)
    set(MERGESHIP_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." CACHE PATH "MergeShip2 repository root")
    set(MERGESHIP_LUS_SOURCE_DIR "${MERGESHIP_ROOT}/Shipwright/libultraship" CACHE PATH "libultraship fork")
    include(${MERGESHIP_ROOT}/Shipwright/CMake/soh-cvars.cmake)
    file(READ ${MERGESHIP_ROOT}/Shipwright/CMake/lus-cvars.cmake _lus_cvars)
    string(REGEX REPLACE "include\\([^)]*\\)" "" _lus_cvars "${_lus_cvars}")
    cmake_language(EVAL CODE "${_lus_cvars}")

    set(SPDLOG_LEVEL_TRACE 0)
    set(SPDLOG_LEVEL_OFF 6)
    set(SPDLOG_MIN_CUTOFF SPDLOG_LEVEL_TRACE CACHE STRING "cutoff at trace")
    set(GFX_DEBUG_DISASSEMBLER ON)
    set(GBI_UCODE F3DEX_GBI_2)
    set(INCLUDE_MPQ_SUPPORT ON)
    add_compile_definitions(CONTROLLERBUTTONS_T=uint32_t)

    set(USE_OPENGLES ON CACHE BOOL "" FORCE)
    set(LUS_SHARED ON CACHE BOOL "" FORCE)
    add_subdirectory(${MERGESHIP_LUS_SOURCE_DIR} ${CMAKE_BINARY_DIR}/libultraship SYSTEM)
    target_compile_definitions(libultraship PUBLIC INCLUDE_MPQ_SUPPORT)
    target_compile_options(libultraship PRIVATE -w)

    find_package(SDL2 REQUIRED)
    add_library(main SHARED main_android.cpp EngineModule.cpp NetService.cpp)
    target_include_directories(main PRIVATE ${MERGESHIP_ROOT}/include)
    target_link_libraries(main PRIVATE libultraship SDL2::SDL2 log android)
    message(STATUS "MergeShip2 Android host: libultraship ABI ${LUS_ABI_ID}")
    return()
endif()

################################################################################
# The browser (web/build_web.ps1, user 2026-12-14: "Make a browser port of Mergeship"): the main module
# mergeship.js/.wasm = libultraship + main_web.cpp; it dlopens soh.wasm and 2ship.wasm (side modules) as Android
# dlopens libsoh.so/lib2ship.so. Dependencies from web/deps' prefix, found here (libultraship's own CMake has no
# Emscripten branch, and editing it would change the ABI id every tree checks). Threads (the games run audio,
# resource loading, saves, logging and the network on them): the page must be cross-origin isolated (COOP/COEP).
################################################################################
if(EMSCRIPTEN)
    set(MERGESHIP_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." CACHE PATH "MergeShip2 repository root")
    set(MERGESHIP_LUS_SOURCE_DIR "${MERGESHIP_ROOT}/Shipwright/libultraship" CACHE PATH "libultraship fork")
    include(${MERGESHIP_ROOT}/Shipwright/CMake/soh-cvars.cmake)
    file(READ ${MERGESHIP_ROOT}/Shipwright/CMake/lus-cvars.cmake _lus_cvars)
    string(REGEX REPLACE "include\\([^)]*\\)" "" _lus_cvars "${_lus_cvars}")
    cmake_language(EVAL CODE "${_lus_cvars}")

    set(SPDLOG_LEVEL_TRACE 0)
    set(SPDLOG_LEVEL_OFF 6)
    set(SPDLOG_MIN_CUTOFF SPDLOG_LEVEL_TRACE CACHE STRING "cutoff at trace")
    set(GFX_DEBUG_DISASSEMBLER ON)
    set(GBI_UCODE F3DEX_GBI_2)
    set(INCLUDE_MPQ_SUPPORT ON)
    add_compile_definitions(CONTROLLERBUTTONS_T=uint32_t)
    # (-fwasm-exceptions: native WebAssembly exceptions in every module; the games catch them)
    # Single-threaded (no -pthread): Discord's Activity frame is not cross-origin isolated, so it has no
    # SharedArrayBuffer and no threads. web/st comes first on every include path: its BS_thread_pool.hpp runs a
    # task at once on the caller's thread (libultraship's resource loader, SoH's saves).
    add_compile_options(-fPIC "$<$<COMPILE_LANGUAGE:CXX>:-fwasm-exceptions>")
    include_directories(BEFORE ${MERGESHIP_ROOT}/web/st)
    add_link_options(-fwasm-exceptions)

    find_package(SDL2 REQUIRED CONFIG)
    find_package(nlohmann_json REQUIRED)
    find_package(tinyxml2 REQUIRED)
    find_package(spdlog REQUIRED)
    find_package(libzip REQUIRED)
    find_package(ZLIB REQUIRED)

    set(USE_OPENGLES ON CACHE BOOL "" FORCE)
    # LUS_SHARED: the same libultraship the engines were built against (LUS_SHARED, its ABI id, LUS_GetAbiId),
    # but as a static archive linked whole into this main module (with no shared-library support CMake builds
    # the SHARED library static), so SDL and ImGui exist once.
    set_property(GLOBAL PROPERTY TARGET_SUPPORTS_SHARED_LIBS FALSE)
    set(LUS_SHARED ON CACHE BOOL "" FORCE)
    add_subdirectory(${MERGESHIP_LUS_SOURCE_DIR} ${CMAKE_BINARY_DIR}/libultraship SYSTEM)
    target_compile_definitions(libultraship PUBLIC INCLUDE_MPQ_SUPPORT)
    # (web/lus_web_compat.h: what libultraship's source needs in a browser build, without editing it)
    target_compile_options(libultraship PRIVATE -w "SHELL:-include ${MERGESHIP_ROOT}/web/lus_web_compat.h")
    target_link_libraries(ImGui PUBLIC SDL2::SDL2-static)

    add_executable(mergeship main_web.cpp EngineModule.cpp NetService.cpp)
    target_include_directories(mergeship PRIVATE ${MERGESHIP_ROOT}/include)
    # Everything the games use from libultraship, SDL and the system libraries lives here, once, all exported, as
    # libultraship.so, libSDL2.so and libc++_shared.so are on Android: MAIN_MODULE=1 opens --whole-archive before the
    # inputs and closes it after the system libraries, so nothing on this link line may close it early: no
    # whole-archive groups of our own, and CMake's WHOLE_ARCHIVE feature (libultraship links StormLib with it) is a
    # plain library here. (Closed early, libc++ came in partly: soh.wasm missed std::bad_optional_access.)
    set(CMAKE_LINK_LIBRARY_USING_WHOLE_ARCHIVE "<LIBRARY>")
    set(CMAKE_LINK_LIBRARY_USING_WHOLE_ARCHIVE_SUPPORTED TRUE)
    target_link_libraries(mergeship PRIVATE libultraship)
    set(MS_WEB_MEMORY "-sINITIAL_MEMORY=768MB" "-sALLOW_MEMORY_GROWTH=1" "-sMAXIMUM_MEMORY=4GB")
    target_link_options(mergeship PRIVATE
        -sMAIN_MODULE=1
        -sSTACK_SIZE=16MB ${MS_WEB_MEMORY}
        -sMIN_WEBGL_VERSION=2 -sMAX_WEBGL_VERSION=2 -sFULL_ES3=1
        -sFORCE_FILESYSTEM=1 -lidbfs.js -sFETCH=1 -sINVOKE_RUN=0 -sEXIT_RUNTIME=0
        "-sEXPORTED_RUNTIME_METHODS=['FS','IDBFS','callMain','ccall','cwrap']"
        -sENVIRONMENT=web,worker -sERROR_ON_UNDEFINED_SYMBOLS=0
        # (while porting: readable JS and runtime checks; MS_WEB_RELEASE=ON drops them)
        $<$<NOT:$<BOOL:${MS_WEB_RELEASE}>>:-sASSERTIONS=1> $<$<NOT:$<BOOL:${MS_WEB_RELEASE}>>:-g2>
        --shell-file ${MERGESHIP_ROOT}/web/shell.html)
    set_target_properties(mergeship PROPERTIES SUFFIX ".html")
    message(STATUS "MergeShip2 browser host: libultraship ABI ${LUS_ABI_ID}")
    return()
endif()

if(NOT MSVC)
    message(FATAL_ERROR "The MergeShip2 host is Windows/MSVC, Android or the browser (Emscripten) only for now.")
endif()

set(MERGESHIP_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." CACHE PATH "MergeShip2 repository root")
set(MERGESHIP_LUS_SOURCE_DIR "${MERGESHIP_ROOT}/Shipwright/libultraship" CACHE PATH
    "libultraship fork checkout (branch mergeship2) to build libultraship.dll from")

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
add_compile_options(/MP /utf-8 /Zc:preprocessor /external:W0 /fp:precise /fp:except-)

################################################################################
# libultraship, configured exactly as Shipwright's top-level CMakeLists configures it
################################################################################
include(${MERGESHIP_ROOT}/Shipwright/CMake/soh-cvars.cmake)
# Shipwright/CMake/lus-cvars.cmake without its trailing include(), which is relative to Shipwright/.
file(READ ${MERGESHIP_ROOT}/Shipwright/CMake/lus-cvars.cmake _lus_cvars)
string(REGEX REPLACE "include\\([^)]*\\)" "" _lus_cvars "${_lus_cvars}")
cmake_language(EVAL CODE "${_lus_cvars}")

set(SPDLOG_LEVEL_TRACE 0)
set(SPDLOG_LEVEL_OFF 6)
set(SPDLOG_MIN_CUTOFF SPDLOG_LEVEL_TRACE CACHE STRING "cutoff at trace")
set(GFX_DEBUG_DISASSEMBLER ON)
set(GBI_UCODE F3DEX_GBI_2)
set(INCLUDE_MPQ_SUPPORT ON)
add_compile_definitions(CONTROLLERBUTTONS_T=uint32_t)

set(LUS_SHARED ON CACHE BOOL "" FORCE)
add_subdirectory(${MERGESHIP_LUS_SOURCE_DIR} ${CMAKE_BINARY_DIR}/libultraship SYSTEM)
target_compile_definitions(libultraship PUBLIC INCLUDE_MPQ_SUPPORT)
target_compile_options(libultraship PRIVATE /w)

################################################################################
# mergeship.exe
################################################################################
add_executable(mergeship
    main.cpp
    EngineModule.cpp
    EngineModule.h
    FrameRecorder.cpp
    FrameRecorder.h
    NetService.cpp
    NetService.h
    Screenshot.cpp
    Screenshot.h
)
target_include_directories(mergeship PRIVATE ${MERGESHIP_ROOT}/include)
target_link_libraries(mergeship PRIVATE libultraship user32 gdi32 ws2_32)
target_compile_definitions(mergeship PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS
                                             SDL_MAIN_HANDLED)
# The games run on this thread. Their static tables (e.g. SoH's randomizer location lists) are built in functions
# with very large frames; 16 MB, as SoH reserves for its ASAN builds, instead of the default 1 MB.
target_link_options(mergeship PRIVATE /SUBSYSTEM:CONSOLE /DEBUG /STACK:16777216)
set_property(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT mergeship)

################################################################################
# Keep every output in this build tree (libultraship's use_props would write <source>/x64/<config>)
################################################################################
function(mergeship_outputs_here dir)
    get_property(_targets DIRECTORY "${dir}" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(_target IN LISTS _targets)
        get_target_property(_type ${_target} TYPE)
        if(NOT _type STREQUAL "INTERFACE_LIBRARY" AND NOT _type STREQUAL "UTILITY")
            set_target_properties(${_target} PROPERTIES
                MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
            # Some (torch, prism) also spell /MT out in their compile options.
            get_target_property(_options ${_target} COMPILE_OPTIONS)
            if(_options)
                list(TRANSFORM _options REPLACE "/MT" "/MD")
                set_target_properties(${_target} PROPERTIES COMPILE_OPTIONS "${_options}")
            endif()
            foreach(_config IN ITEMS Debug Release RelWithDebInfo MinSizeRel)
                string(TOUPPER ${_config} _config_u)
                foreach(_kind IN ITEMS RUNTIME LIBRARY ARCHIVE PDB)
                    set_target_properties(${_target} PROPERTIES
                        ${_kind}_OUTPUT_DIRECTORY_${_config_u} "${CMAKE_BINARY_DIR}/${_config}")
                endforeach()
            endforeach()
        endif()
    endforeach()
    get_property(_subdirs DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
    foreach(_subdir IN LISTS _subdirs)
        mergeship_outputs_here("${_subdir}")
    endforeach()
endfunction()
mergeship_outputs_here(${CMAKE_CURRENT_SOURCE_DIR})

message(STATUS "MergeShip2 host: libultraship ABI ${LUS_ABI_ID}")
