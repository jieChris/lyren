# Pinned header-only dependencies are fetched here. Runtime libraries, Wayland
# protocols, and standard system headers come from host packages.
include(FetchContent)

FetchContent_Declare(
  glaze
  URL https://github.com/stephenberry/glaze/archive/refs/tags/v9.0.0.tar.gz
  URL_HASH
    SHA256=dd7b033c5bf6e4308615bb7834c541291d5b20f64121d9a68222a39414635517
  SOURCE_SUBDIR none)
FetchContent_Declare(
  nanosvg
  URL https://github.com/memononen/nanosvg/archive/239e102ec2c691f2902e20ace2ed36ee4a35cfe6.tar.gz
  URL_HASH
    SHA256=2bc68bdb518d7800252042e5cad50a0ab321596f0cbf49ef2a752926329063d2
  SOURCE_SUBDIR none)
FetchContent_Declare(
  nexus
  URL https://github.com/huxint/nexus/archive/97ce2588df71cb4f7274d820c7db6da213e0fa1b.tar.gz
  URL_HASH
    SHA256=0919892f04425507f0d53caa929a9421584c2eedbc8b4e1d9b8170305c034b6a
  SOURCE_SUBDIR none)
FetchContent_MakeAvailable(glaze nanosvg nexus)

add_library(glaze INTERFACE)
target_include_directories(glaze SYSTEM INTERFACE ${glaze_SOURCE_DIR}/include)
add_library(nanosvg INTERFACE)
target_include_directories(nanosvg SYSTEM INTERFACE ${nanosvg_SOURCE_DIR}/src)

find_package(Threads REQUIRED)
add_library(nexus INTERFACE)
target_include_directories(nexus SYSTEM INTERFACE ${nexus_SOURCE_DIR}/include)
target_link_libraries(nexus INTERFACE Threads::Threads)

find_package(VulkanHeaders REQUIRED)
if(BUILD_TESTING)
  find_package(doctest REQUIRED)
endif()

# Host system libraries via pkg-config (giflib does not ship a .pc file).
find_package(PkgConfig REQUIRED)
set(LYREN_MEDIA_PKGS libcurl libcrypto zlib libmpg123 flac ogg opus vorbisfile)
set(LYREN_UI_PKGS xkbcommon freetype2 harfbuzz fontconfig libpng)
if(APPLE)
  # macOS: no systemd, PipeWire or Wayland. C++ libraries must share the GCC
  # runtime, so TagLib and fdk-aac (gone from Homebrew) are built here.
  pkg_check_modules(MEDIA REQUIRED IMPORTED_TARGET ${LYREN_MEDIA_PKGS})
  pkg_check_modules(UI REQUIRED IMPORTED_TARGET ${LYREN_UI_PKGS})
  # MoltenVK is linked itself, without the Vulkan loader: the app then needs no
  # driver manifest and never picks up another driver or layer.
  find_library(MOLTENVK_LIBRARY MoltenVK REQUIRED)
  target_link_libraries(PkgConfig::UI INTERFACE ${MOLTENVK_LIBRARY})
  # Static, and built per build directory (the sources stay shared between presets).
  set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
  set(BUILD_SHARED_LIBS OFF)
  set(BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
  set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(BUILD_BINDINGS OFF CACHE BOOL "" FORCE)
  set(BUILD_TESTING_SAVED ${BUILD_TESTING})
  set(BUILD_TESTING OFF)
  FetchContent_Declare(
    fdk_aac
    URL https://github.com/mstorsjo/fdk-aac/archive/refs/tags/v2.0.3.tar.gz
    URL_HASH
      SHA256=e25671cd96b10bad896aa42ab91a695a9e573395262baed4e4a2ff178d6a3a78
    BINARY_DIR ${CMAKE_BINARY_DIR}/_deps/fdk_aac-build
    EXCLUDE_FROM_ALL)
  FetchContent_Declare(
    taglib
    URL https://github.com/taglib/taglib/releases/download/v2.1.1/taglib-2.1.1.tar.gz
    URL_HASH
      SHA256=3716d31f7c83cbf17b67c8cf44dd82b2a2f17e6780472287a16823e70305ddba
    BINARY_DIR ${CMAKE_BINARY_DIR}/_deps/taglib-build
    EXCLUDE_FROM_ALL)
  FetchContent_MakeAvailable(fdk_aac taglib)
  set(BUILD_TESTING ${BUILD_TESTING_SAVED})
  # TagLib's own warnings are not ours to fix.
  target_compile_options(tag PRIVATE -w)
  target_compile_options(fdk-aac PRIVATE -w)
  # Both are included the way their installs lay headers out: <taglib/x.h>, <fdk-aac/x.h>.
  set(staged ${CMAKE_BINARY_DIR}/staged-include)
  file(GLOB_RECURSE taglib_headers ${taglib_SOURCE_DIR}/taglib/*.h ${taglib_SOURCE_DIR}/taglib/*.tcc)
  file(COPY ${taglib_headers} DESTINATION ${staged}/taglib)
  file(GLOB fdk_headers ${fdk_aac_SOURCE_DIR}/libAACdec/include/*.h ${fdk_aac_SOURCE_DIR}/libSYS/include/*.h)
  file(COPY ${fdk_headers} DESTINATION ${staged}/fdk-aac)
  add_library(lyren_taglib INTERFACE)
  target_link_libraries(lyren_taglib INTERFACE tag)
  target_include_directories(lyren_taglib SYSTEM INTERFACE ${staged} ${staged}/taglib ${taglib_BINARY_DIR})
  add_library(PkgConfig::TAGLIB ALIAS lyren_taglib)
  target_link_libraries(PkgConfig::MEDIA INTERFACE fdk-aac)
  target_include_directories(PkgConfig::MEDIA SYSTEM INTERFACE ${staged})
else()
  pkg_check_modules(SDBUS REQUIRED IMPORTED_TARGET libsystemd)
  pkg_check_modules(MEDIA REQUIRED IMPORTED_TARGET ${LYREN_MEDIA_PKGS} fdk-aac)
  pkg_check_modules(PIPEWIRE REQUIRED libpipewire-0.3)
  pkg_check_modules(UI REQUIRED IMPORTED_TARGET ${LYREN_UI_PKGS} vulkan wayland-client)
  pkg_check_modules(TAGLIB REQUIRED IMPORTED_TARGET taglib)
endif()
pkg_check_modules(
  IMAGE
  REQUIRED
  IMPORTED_TARGET
  libjpeg
  libturbojpeg
  libwebp
  libwebpdemux)
find_package(GIF REQUIRED)
pkg_check_modules(QRENCODE REQUIRED IMPORTED_TARGET libqrencode)
pkg_check_modules(SQLITE3 REQUIRED IMPORTED_TARGET sqlite3)
