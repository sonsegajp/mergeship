# MergeShip2: archive.dll (libarchive) for the PC Mod Finder (include/mergeship/ModFinderPc.hpp), one DLL with zlib,
# bzip2, lzma and zstd inside. Its own triplet, so the games' packages (x64-windows-static-md) keep their cached builds.
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_BUILD_TYPE release)
if(PORT STREQUAL "libarchive")
    set(VCPKG_LIBRARY_LINKAGE dynamic)
endif()
