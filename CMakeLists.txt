cmake_minimum_required(VERSION 3.5)
project(pvr.coax)

set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} ${PROJECT_SOURCE_DIR})

find_package(Kodi REQUIRED)
# NOTE (Plan B B0/B1): nlohmann/json is a pinned, vendored single header
# (third_party/json.hpp, v3.11.3 — see third_party/README.md). It is NOT
# fetched by CMake. No find_package() for it is used on purpose: the core
# stays Kodi-free and dependency-free apart from that one header.

# libcurl for the adapter's CurlTransport (Plan B B3). The Kodi dev-kit
# exposes no curl headers to addons (verified 2026-12-14, see
# docs/B3-HEADERS.md), so this is a plain find_package in the same idiom
# as the reference addons' pugixml/ZLIB deps.
find_package(CURL REQUIRED)

# Kodi major to build against: "Omega" (default, PVR API 8.x) or
# "Piers" (PVR API 9.x). Maps to the COAX_KODI_TARGET preprocessor
# define (numeric PVR-API major: 8 or 9) that selects the core
# translator branch in src/kodi/CInstanceCoax.h; that header also
# derives the major from the dev-kit headers themselves and #errors
# on a mismatch, so a wrong value here fails the compile, never
# silently picks the wrong GetChannelStreamProperties signature.
#
# Selection precedence (highest first):
#   1. an explicit -DCOAX_KODI_TARGET=<Omega|Piers|8|9> on THIS
#      addon's configure (cache value; a plain set(CACHE) below
#      never overrides it);
#   2. the COAX_KODI_TARGET environment variable, used only as the
#      cache-string DEFAULT when no -D was given. This is the path
#      CI uses: the xbmc cmake/addons recipe configures this addon
#      through ExternalProject with a fixed BUILD_ARGS list
#      (xbmc cmake/addons/CMakeLists.txt: BUILD_ARGS at :85,
#      externalproject_add CMAKE_ARGS ${BUILD_ARGS} at :438 Omega /
#      :440 Piers), so a -D on the OUTER configure is silently NOT
#      forwarded to the addon — the variable would sit in the outer
#      build's cache and do nothing. The env var instead reaches
#      the addon configure, which runs under `make` at build time,
#      through normal process-environment inheritance;
#   3. "Omega".
# Numeric 8/9 are accepted aliases (normalized to Omega/Piers in
# the cache) because the preprocessor define carries those numbers
# and task wording often spells the target that way.
set(_coax_kodi_target_default "Omega")
if(DEFINED ENV{COAX_KODI_TARGET} AND NOT "$ENV{COAX_KODI_TARGET}" STREQUAL "")
  set(_coax_kodi_target_default "$ENV{COAX_KODI_TARGET}")
endif()
set(COAX_KODI_TARGET "${_coax_kodi_target_default}" CACHE STRING "Kodi major: Omega (PVR API 8.x) or Piers (PVR API 9.x)")
set_property(CACHE COAX_KODI_TARGET PROPERTY STRINGS Omega Piers 8 9)
if(COAX_KODI_TARGET STREQUAL "8")
  set(COAX_KODI_TARGET "Omega" CACHE STRING "Kodi major: Omega (PVR API 8.x) or Piers (PVR API 9.x)" FORCE)
elseif(COAX_KODI_TARGET STREQUAL "9")
  set(COAX_KODI_TARGET "Piers" CACHE STRING "Kodi major: Omega (PVR API 8.x) or Piers (PVR API 9.x)" FORCE)
endif()
unset(_coax_kodi_target_default)
if(COAX_KODI_TARGET STREQUAL "Piers")
  add_definitions(-DCOAX_KODI_TARGET=9)
elseif(COAX_KODI_TARGET STREQUAL "Omega")
  add_definitions(-DCOAX_KODI_TARGET=8)
else()
  message(FATAL_ERROR "COAX_KODI_TARGET must be Omega/8 or Piers/9 (via -D or env var), got '${COAX_KODI_TARGET}'")
endif()

include_directories(${KODI_INCLUDE_DIR}/..
                    ${PROJECT_SOURCE_DIR}/src
                    ${PROJECT_SOURCE_DIR}/third_party
                    ${CURL_INCLUDE_DIRS})

set(DEPLIBS ${CURL_LIBRARIES})
if(WIN32)
  set(DEPLIBS ${DEPLIBS} ws2_32)
endif()

set(PVRCOAX_SOURCES src/kodi/addon.cpp
                    src/kodi/CInstanceCoax.cpp
                    src/kodi/CurlTransport.cpp
                    src/kodi/LocalDiscovery.cpp
                    src/kodi/PlayerEvents.cpp
                    src/kodi/Report.cpp
                    src/core/Report.cpp
                    src/core/CoaxClient.cpp
                    src/core/DrmWatch.cpp
                    src/core/Mdns.cpp
                    src/core/Parse.cpp
                    src/core/Play.cpp
                    src/core/Playing.cpp
                    src/core/Session.cpp
                    src/core/Translate.cpp)

set(PVRCOAX_HEADERS src/kodi/CInstanceCoax.h
                    src/kodi/CurlTransport.h
                    src/kodi/LocalDiscovery.h
                    src/core/CoaxClient.h
                    src/core/DrmWatch.h
                    src/kodi/PlayerEvents.h
                    src/core/Mdns.h
                    src/core/Types.h
                    src/core/Parse.h
                    src/core/Play.h
                    src/core/Playing.h
                    src/core/Report.h
                    src/core/Session.h
                    src/core/Translate.h)

# B0-verified argument order (hdhomerun/iptvsimple):
#   build_addon(<addon-id> <prefix> DEPLIBS)
# i.e. pvr.coax / PVRCOAX, NOT the prefix first.
# No explicit install list for resources/ here (none in the
# reference CMakeLists either): build_addon packages the addon
# tree, which carries resources/instance-settings.xml — the
# per-instance settings file (verdict + xbmc citations in that
# file's header; settings.xml would be the global scope).
build_addon(pvr.coax PVRCOAX DEPLIBS)

if(ANDROID)
  # Keep the static libcurl and OpenSSL private: Kodi loads its own copies.
  target_link_options(pvr.coax PRIVATE -Wl,--exclude-libs,ALL)
endif()

include(CPack)
