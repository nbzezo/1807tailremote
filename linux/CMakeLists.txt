cmake_minimum_required(VERSION 3.20)
project(TailRemoteLinux LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

# Reuse shared pure-C11 TailRTC with minimal server-only Mbed TLS 3.6.4
set(TAILRTC_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(TAILRTC_DTLS_SERVER_ONLY ON CACHE BOOL "" FORCE)
if(NOT DEFINED MBEDTLS_INCLUDE_DIR AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../tailrtc/.deps/mbedtls-min/include")
  set(MBEDTLS_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../tailrtc/.deps/mbedtls-min/include" CACHE PATH "" FORCE)
endif()
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../tailrtc" "${CMAKE_CURRENT_BINARY_DIR}/tailrtc")

find_package(PkgConfig REQUIRED)
pkg_check_modules(WAYLAND_CLIENT REQUIRED IMPORTED_TARGET wayland-client)
pkg_check_modules(WAYLAND_PROTOCOLS REQUIRED wayland-protocols)
pkg_get_variable(WAYLAND_PROTOCOLS_DIR wayland-protocols pkgdatadir)
find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)
pkg_check_modules(PIPEWIRE QUIET IMPORTED_TARGET libpipewire-0.3)
option(TAILREMOTE_USE_PORTAL "Use GNOME XDG Desktop Portal capture and input" OFF)
if(TAILREMOTE_USE_PORTAL)
  pkg_check_modules(GIO REQUIRED IMPORTED_TARGET gio-unix-2.0)
  if(NOT PIPEWIRE_FOUND)
    message(FATAL_ERROR "The GNOME portal backend requires libpipewire-0.3-dev")
  endif()
endif()

set(TR_WL_GENERATED_HDRS "")
set(TR_WL_GENERATED_SRCS "")

function(tr_add_wayland_protocol XML_PATH NAME)
  set(_hdr "${CMAKE_CURRENT_BINARY_DIR}/${NAME}-client-protocol.h")
  set(_src "${CMAKE_CURRENT_BINARY_DIR}/${NAME}-protocol.c")
  add_custom_command(
    OUTPUT "${_hdr}"
    COMMAND ${WAYLAND_SCANNER} client-header "${XML_PATH}" "${_hdr}"
    DEPENDS "${XML_PATH}"
    COMMENT "Generating ${NAME}-client-protocol.h"
  )
  add_custom_command(
    OUTPUT "${_src}"
    COMMAND ${WAYLAND_SCANNER} private-code "${XML_PATH}" "${_src}"
    DEPENDS "${XML_PATH}"
    COMMENT "Generating ${NAME}-protocol.c"
  )
  list(APPEND TR_WL_GENERATED_HDRS "${_hdr}")
  list(APPEND TR_WL_GENERATED_SRCS "${_src}")
  set(TR_WL_GENERATED_HDRS "${TR_WL_GENERATED_HDRS}" PARENT_SCOPE)
  set(TR_WL_GENERATED_SRCS "${TR_WL_GENERATED_SRCS}" PARENT_SCOPE)
endfunction()

tr_add_wayland_protocol("${CMAKE_CURRENT_SOURCE_DIR}/protocols/wlr-screencopy-unstable-v1.xml" "wlr-screencopy-unstable-v1")
tr_add_wayland_protocol("${WAYLAND_PROTOCOLS_DIR}/unstable/linux-dmabuf/linux-dmabuf-unstable-v1.xml" "linux-dmabuf-unstable-v1")
tr_add_wayland_protocol("${CMAKE_CURRENT_SOURCE_DIR}/protocols/wlr-virtual-pointer-unstable-v1.xml" "wlr-virtual-pointer-unstable-v1")
tr_add_wayland_protocol("${CMAKE_CURRENT_SOURCE_DIR}/protocols/wlr-layer-shell-unstable-v1.xml" "wlr-layer-shell-unstable-v1")
tr_add_wayland_protocol("${CMAKE_CURRENT_SOURCE_DIR}/protocols/virtual-keyboard-unstable-v1.xml" "virtual-keyboard-unstable-v1")
tr_add_wayland_protocol("${WAYLAND_PROTOCOLS_DIR}/unstable/idle-inhibit/idle-inhibit-unstable-v1.xml" "idle-inhibit-unstable-v1")
tr_add_wayland_protocol("${WAYLAND_PROTOCOLS_DIR}/stable/xdg-shell/xdg-shell.xml" "xdg-shell")

add_library(tailopus STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/../windows/host/TailOpus.c"
)
target_include_directories(tailopus PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/../windows/host"
)
target_compile_options(tailopus PRIVATE
  $<$<CONFIG:Release>:-Os>
  $<$<NOT:$<CONFIG:Release>>:-O2>
  -ffunction-sections -fdata-sections
  $<$<CONFIG:Release>:-fvisibility=hidden -fno-exceptions -fno-unwind-tables -fno-asynchronous-unwind-tables -fomit-frame-pointer -fno-ident -fmerge-all-constants>
  $<$<AND:$<CONFIG:Release>,$<C_COMPILER_ID:GNU>>:-flto=auto>
)

add_library(tailhttp STATIC
  src/tailhttp.c
)
target_include_directories(tailhttp PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_definitions(tailhttp PRIVATE _GNU_SOURCE)
target_compile_options(tailhttp PRIVATE
  -Wall -Wextra -Werror
  $<$<C_COMPILER_ID:GNU>:-Wno-format-truncation>
  $<$<CONFIG:Release>:-Os -ffunction-sections -fdata-sections -fvisibility=hidden -fno-exceptions -fno-unwind-tables -fno-asynchronous-unwind-tables -fomit-frame-pointer -fno-ident -fmerge-all-constants>
  $<$<AND:$<CONFIG:Release>,$<C_COMPILER_ID:GNU>>:-flto=auto>
)
target_link_options(tailhttp INTERFACE
  $<$<AND:$<CONFIG:Release>,$<C_COMPILER_ID:GNU>>:-flto=auto>
)
target_link_libraries(tailhttp PRIVATE pthread)

set(TR_LINUX_SOURCES
  src/tr_json.c
  src/tr_tailscale.c
  src/tr_transfer.c
  src/tr_wol.c
  src/tr_host.c
  src/tr_capture_hypr.c
  src/tr_encoder_nvenc.c
  src/tr_encoder_vaapi.c
  src/tr_encoder.c
  src/tr_input_wayland.c
  src/tr_clipboard_wayland.c
  src/tr_wayland_dnd.c
  src/tr_drop_target_hypr.c
  src/tr_audio_pipewire.c
  src/tr_omarchy.c
  src/tr_panel_wayland.c
  "${CMAKE_CURRENT_SOURCE_DIR}/../windows/panel/MiniQr.c"
  src/main.c
  ${TR_WL_GENERATED_SRCS}
  ${TR_WL_GENERATED_HDRS}
)

add_executable(tailremote ${TR_LINUX_SOURCES})
if(TAILREMOTE_USE_PORTAL)
  list(REMOVE_ITEM TR_LINUX_SOURCES src/tr_capture_hypr.c src/tr_input_wayland.c src/tr_clipboard_wayland.c)
  set_property(TARGET tailremote PROPERTY SOURCES ${TR_LINUX_SOURCES} src/tr_desktop_portal.c)
  target_compile_definitions(tailremote PRIVATE TAILREMOTE_USE_PORTAL=1)
  target_link_libraries(tailremote PRIVATE PkgConfig::GIO)
endif()
target_include_directories(tailremote PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/../windows/panel"
  "${CMAKE_CURRENT_BINARY_DIR}"
)
if(NOT DEFINED TAILREMOTE_VERSION)
  set(TAILREMOTE_VERSION "2.0.5")
endif()
target_compile_definitions(tailremote PRIVATE
  TAILREMOTE_VERSION="${TAILREMOTE_VERSION}"
  TAILREMOTE_HAS_VAAPI=1
  _GNU_SOURCE
)
target_compile_options(tailremote PRIVATE
  -Wall -Wextra -Werror
  $<$<C_COMPILER_ID:GNU>:-Wno-format-truncation>
  $<$<CONFIG:Release>:-Os -ffunction-sections -fdata-sections -fvisibility=hidden -fno-exceptions -fno-unwind-tables -fno-asynchronous-unwind-tables -fomit-frame-pointer -fno-ident -fmerge-all-constants>
  $<$<AND:$<CONFIG:Release>,$<C_COMPILER_ID:GNU>>:-flto=auto>
)
set_source_files_properties(${TR_WL_GENERATED_SRCS} PROPERTIES COMPILE_OPTIONS "-Wno-unused-parameter")

target_link_options(tailremote PRIVATE
  $<$<CONFIG:Release>:-Wl,--gc-sections -Wl,--as-needed -Wl,--build-id=none>
  $<$<AND:$<CONFIG:Release>,$<C_COMPILER_ID:GNU>>:-flto=auto>
)
target_link_libraries(tailremote PRIVATE
  tailrtc
  tailopus
  tailhttp
  PkgConfig::WAYLAND_CLIENT
  dl
  pthread
  m
)
if(PIPEWIRE_FOUND)
  target_compile_definitions(tailremote PRIVATE TAILREMOTE_HAS_PIPEWIRE=1)
  target_link_libraries(tailremote PRIVATE PkgConfig::PIPEWIRE)
endif()

# Shared install layout for source installs and Debian/Ubuntu packages.
include(GNUInstallDirs)
install(TARGETS tailremote RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../web/"
  DESTINATION ${CMAKE_INSTALL_DATADIR}/tailremote/web)
install(FILES packaging/tailremote.desktop
  DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/../web/icon.svg"
  DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps
  RENAME tailremote.svg)
configure_file(packaging/tailremote-host.service.in tailremote-host.service @ONLY)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/tailremote-host.service"
  DESTINATION lib/systemd/user)
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/../LICENSE"
  DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/tailremote)

set(CPACK_GENERATOR DEB)
set(CPACK_PACKAGE_NAME tailremote)
set(CPACK_PACKAGE_VERSION "${TAILREMOTE_VERSION}")
set(CPACK_PACKAGE_CONTACT "https://github.com/nbzezo/1807tailremote/issues")
set(CPACK_DEBIAN_PACKAGE_MAINTAINER "nbzezo")
set(CPACK_DEBIAN_PACKAGE_HOMEPAGE "https://github.com/nbzezo/1807tailremote")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Remote desktop host over Tailscale or LAN")
set(CPACK_DEBIAN_PACKAGE_SECTION net)
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_DEPENDS "wl-clipboard, curl")
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "pipewire, wireplumber, libva2, libgbm1")
if(TAILREMOTE_USE_PORTAL)
  string(APPEND CPACK_DEBIAN_PACKAGE_DEPENDS ", xdg-desktop-portal, xdg-desktop-portal-gnome")
endif()
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
include(CPack)

include(CTest)
if(BUILD_TESTING)
  if(TAILREMOTE_USE_PORTAL)
    add_executable(test_portal tests/test_portal.c src/tr_desktop_portal.c)
    target_include_directories(test_portal PRIVATE include src)
    target_compile_definitions(test_portal PRIVATE _GNU_SOURCE)
    target_compile_options(test_portal PRIVATE -Wall -Wextra -Werror)
    target_link_libraries(test_portal PRIVATE PkgConfig::GIO PkgConfig::PIPEWIRE pthread m)
    add_test(NAME test_portal COMMAND test_portal)
    set_tests_properties(test_portal PROPERTIES TIMEOUT 45)
    add_executable(test_portal_video tests/test_portal_video.c)
    target_include_directories(test_portal_video PRIVATE include src)
    target_compile_definitions(test_portal_video PRIVATE _GNU_SOURCE)
    target_compile_options(test_portal_video PRIVATE -Wall -Wextra -Werror -UNDEBUG)
    target_link_libraries(test_portal_video PRIVATE PkgConfig::GIO PkgConfig::PIPEWIRE pthread m)
    add_test(NAME test_portal_video COMMAND test_portal_video)
  endif()
  add_executable(test_wol
    tests/test_wol.c
    src/tr_wol.c
    src/tr_json.c
  )
  target_include_directories(test_wol PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  )
  target_compile_definitions(test_wol PRIVATE _GNU_SOURCE)
  target_compile_options(test_wol PRIVATE
    -Wall -Wextra -Werror
    $<$<C_COMPILER_ID:GNU>:-Wno-format-truncation>
  )
  add_test(NAME test_wol COMMAND test_wol)

  add_executable(tailhttp_test_host
    tests/tailhttp_test_host.c
    src/tr_json.c
  )
  target_include_directories(tailhttp_test_host PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  )
  target_compile_definitions(tailhttp_test_host PRIVATE _GNU_SOURCE)
  target_compile_options(tailhttp_test_host PRIVATE
    -Wall -Wextra -Werror
    $<$<C_COMPILER_ID:GNU>:-Wno-format-truncation>
  )
  target_link_libraries(tailhttp_test_host PRIVATE
    tailhttp
    pthread
  )

  find_package(Python3 COMPONENTS Interpreter QUIET)
  if(Python3_Interpreter_FOUND)
    add_test(
      NAME test_tailhttp_contract
      COMMAND ${Python3_EXECUTABLE}
        "${CMAKE_CURRENT_SOURCE_DIR}/../tests/linux/test_tailhttp_contract.py"
        --host $<TARGET_FILE:tailhttp_test_host>
    )
  endif()
endif()
