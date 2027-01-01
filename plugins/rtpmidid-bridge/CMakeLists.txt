option(RTPMIDID_BRIDGE_FMT_HEADER_ONLY
  "Compile fmt header-only so the .clap has no libfmt runtime dependency" OFF)
pkg_check_modules(CLAP REQUIRED clap)
pkg_check_modules(X11 REQUIRED x11)
pkg_check_modules(CAIRO REQUIRED cairo-xlib)
message(STATUS "Using system CLAP ${CLAP_VERSION}")

if (RTPMIDID_BRIDGE_FMT_HEADER_ONLY)
  target_compile_definitions(rtpmidid-static PUBLIC FMT_HEADER_ONLY)
  set(RTPMIDID_BRIDGE_FMT_LIBRARIES "")
else()
  set(RTPMIDID_BRIDGE_FMT_LIBRARIES ${FMT_LIBRARIES})
endif()

# The plugin and CLI link librtpmidid statically so the .clap can be copied
# without a runtime dependency on librtpmidid.so. Static objects need -fPIC.
set_target_properties(rtpmidid-static PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(rtpmidid-bridge-engine STATIC engine.cpp)
set_target_properties(rtpmidid-bridge-engine PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(rtpmidid-bridge-engine
  PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)
target_link_libraries(rtpmidid-bridge-engine
  PUBLIC
    rtpmidid-static
    ${RTPMIDID_BRIDGE_FMT_LIBRARIES}
    pthread
)

add_library(rtpmidid-bridge MODULE
  clap_plugin.cpp
  gui.cpp
  gui_input.cpp
  gui_layout.cpp
  gui_scroll.cpp
  gui_style.cpp
  gui_view.cpp
  gui_window_state.cpp
)
set_target_properties(rtpmidid-bridge PROPERTIES
  PREFIX ""
  OUTPUT_NAME "rtpmidid-bridge"
  SUFFIX ".clap"
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON
)
target_include_directories(rtpmidid-bridge PRIVATE
  ${CLAP_INCLUDE_DIRS}
  ${X11_INCLUDE_DIRS}
  ${CAIRO_INCLUDE_DIRS}
)
target_compile_options(rtpmidid-bridge PRIVATE
  ${CLAP_CFLAGS_OTHER}
  ${X11_CFLAGS_OTHER}
  ${CAIRO_CFLAGS_OTHER}
)
target_link_libraries(rtpmidid-bridge PRIVATE
  rtpmidid-bridge-engine
  ${CLAP_LIBRARIES}
  ${X11_LIBRARIES}
  ${CAIRO_LIBRARIES}
)
# Plugin hosts are often older runtimes (for example Bitwig Studio's Flatpak
# org.freedesktop.Platform). The host compiler may require a newer GLIBCXX
# than the host ships, so link the C++ runtime into the plugin.
# Only clap_entry (marked CLAP_EXPORT) must be exported; do not leak
# librtpmidid/Avahi/static libstdc++ symbols into the host process.
target_link_options(rtpmidid-bridge PRIVATE
  -static-libstdc++ -static-libgcc -Wl,--exclude-libs,ALL)

add_executable(rtpmidid-bridge-cli cli.cpp)
target_link_libraries(rtpmidid-bridge-cli PRIVATE rtpmidid-bridge-engine)

if (ENABLE_TESTS AND NOT LIBS_ONLY)
  add_executable(test_rtpmidid_bridge test_rtpmidid_bridge.cpp)
  target_link_libraries(test_rtpmidid_bridge PRIVATE
    rtpmidid-bridge-engine
    ${CMAKE_DL_LIBS}
    ${X11_LIBRARIES}
  )
  target_include_directories(test_rtpmidid_bridge PRIVATE
    ${CMAKE_SOURCE_DIR}/tests
    ${CLAP_INCLUDE_DIRS}
    ${X11_INCLUDE_DIRS}
  )
  target_compile_options(test_rtpmidid_bridge PRIVATE
    ${CLAP_CFLAGS_OTHER}
    ${X11_CFLAGS_OTHER}
  )
  add_test(NAME test_rtpmidid_bridge COMMAND ${CMAKE_COMMAND} -E env
    RTPMIDID_CLAP_PLUGIN=$<TARGET_FILE:rtpmidid-bridge>
    $<TARGET_FILE:test_rtpmidid_bridge>)
endif()
