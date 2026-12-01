cmake_minimum_required(VERSION 3.21)

project(arcConnect VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(ARC_BUILD_RELAY "Relay-Server bauen" ON)
option(ARC_BUILD_CLIENTS "Host und Viewer bauen (nur Windows)" ${WIN32})

# --- Abhängigkeiten (über vcpkg, siehe vcpkg.json) ---------------------------
find_package(Threads REQUIRED)
find_package(OpenSSL REQUIRED)

# Boost.Beast/Asio sind Header-only. vcpkg liefert Boost::beast,
# Systempakete (z. B. Ubuntu libboost-dev) nur Boost::headers.
find_package(boost_beast CONFIG QUIET)
if(boost_beast_FOUND)
  set(ARC_BOOST_TARGETS Boost::beast)
else()
  find_package(Boost 1.75 REQUIRED)
  set(ARC_BOOST_TARGETS Boost::headers)
endif()

if(MSVC)
  add_compile_options(/W4 /utf-8 /permissive- /bigobj)
else()
  add_compile_options(-Wall -Wextra)
endif()

# --- Gemeinsamer Code ---------------------------------------------------------
add_library(arc_common STATIC common/ws_client.cpp)
target_include_directories(arc_common PUBLIC common)
target_link_libraries(arc_common PUBLIC ${ARC_BOOST_TARGETS} OpenSSL::SSL OpenSSL::Crypto Threads::Threads)
if(WIN32)
  target_compile_definitions(arc_common PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 UNICODE _UNICODE)
  target_link_libraries(arc_common PUBLIC ws2_32 mswsock crypt32)
endif()

# --- Relay --------------------------------------------------------------------
if(ARC_BUILD_RELAY)
  add_executable(arc-relay relay/main.cpp)
  target_link_libraries(arc-relay PRIVATE ${ARC_BOOST_TARGETS} OpenSSL::SSL OpenSSL::Crypto Threads::Threads)
  if(WIN32)
    target_compile_definitions(arc-relay PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
    target_link_libraries(arc-relay PRIVATE ws2_32 mswsock)
  endif()
  install(TARGETS arc-relay RUNTIME DESTINATION bin)
endif()

# --- Host und Viewer (Windows) -----------------------------------------------
if(ARC_BUILD_CLIENTS)
  if(NOT WIN32)
    message(FATAL_ERROR "Host und Viewer gibt es nur für Windows (ARC_BUILD_CLIENTS=OFF setzen).")
  endif()

  find_package(libjpeg-turbo CONFIG REQUIRED)
  if(TARGET libjpeg-turbo::turbojpeg-static)
    set(ARC_TURBOJPEG libjpeg-turbo::turbojpeg-static)
  else()
    set(ARC_TURBOJPEG libjpeg-turbo::turbojpeg)
  endif()

  add_executable(arc-host host/main.cpp host/capture.cpp host/input.cpp)
  target_link_libraries(arc-host PRIVATE arc_common ${ARC_TURBOJPEG} d3d11 dxgi user32)

  add_executable(arc-viewer viewer/main.cpp)
  target_link_libraries(arc-viewer PRIVATE arc_common ${ARC_TURBOJPEG} user32 gdi32)

  install(TARGETS arc-host arc-viewer RUNTIME DESTINATION bin)
endif()

# --- Test für das Relay ------------------------------------------------------
option(ARC_BUILD_TESTS "End-to-End-Test für das Relay bauen" OFF)
if(ARC_BUILD_TESTS)
  add_executable(arc-relay-test tests/relay_test.cpp)
  target_link_libraries(arc-relay-test PRIVATE arc_common)
endif()
