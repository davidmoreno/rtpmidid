option(CLAP_MIDI_SINK_FMT_HEADER_ONLY
  "Compile fmt header-only so the .clap has no libfmt runtime dependency" OFF)
pkg_check_modules(CLAP REQUIRED clap)
pkg_check_modules(X11 REQUIRED x11)
pkg_check_modules(CAIRO REQUIRED cairo-xlib)
message(STATUS "Using system CLAP ${CLAP_VERSION}")

if (CLAP_MIDI_SINK_FMT_HEADER_ONLY)
  target_compile_definitions(rtpmidid-static PUBLIC FMT_HEADER_ONLY)
  set(CLAP_MIDI_SINK_FMT_LIBRARIES "")
else()
  set(CLAP_MIDI_SINK_FMT_LIBRARIES ${FMT_LIBRARIES})
endif()

# The plugin and CLI link librtpmidid statically so the .clap can be copied
# without a runtime dependency on librtpmidid.so. Static objects need -fPIC.
set_target_properties(rtpmidid-static PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(rtpmidid-clap-midi-sink-engine STATIC engine.cpp)
set_target_properties(rtpmidid-clap-midi-sink-engine PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(rtpmidid-clap-midi-sink-engine
  PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)
target_link_libraries(rtpmidid-clap-midi-sink-engine
  PUBLIC
    rtpmidid-static
    ${CLAP_MIDI_SINK_FMT_LIBRARIES}
    pthread
)

add_library(rtpmidid-clap-midi-sink MODULE
  clap_plugin.cpp
  gui.cpp
  gui_input.cpp
  gui_layout.cpp
  gui_scroll.cpp
  gui_style.cpp
  gui_view.cpp
  gui_window_state.cpp
)
set_target_properties(rtpmidid-clap-midi-sink PROPERTIES
  PREFIX ""
  OUTPUT_NAME "rtpmidid-clap-midi-sink"
  SUFFIX ".clap"
)
target_include_directories(rtpmidid-clap-midi-sink PRIVATE
  ${CLAP_INCLUDE_DIRS}
  ${X11_INCLUDE_DIRS}
  ${CAIRO_INCLUDE_DIRS}
)
target_compile_options(rtpmidid-clap-midi-sink PRIVATE
  ${CLAP_CFLAGS_OTHER}
  ${X11_CFLAGS_OTHER}
  ${CAIRO_CFLAGS_OTHER}
)
target_link_libraries(rtpmidid-clap-midi-sink PRIVATE
  rtpmidid-clap-midi-sink-engine
  ${CLAP_LIBRARIES}
  ${X11_LIBRARIES}
  ${CAIRO_LIBRARIES}
)
# Plugin hosts are often older runtimes (for example Bitwig Studio's Flatpak
# org.freedesktop.Platform). The host compiler may require a newer GLIBCXX
# than the host ships, so link the C++ runtime into the plugin.
target_link_options(rtpmidid-clap-midi-sink PRIVATE -static-libstdc++ -static-libgcc)

add_executable(rtpmidid-clap-midi-sink-cli cli.cpp)
target_link_libraries(rtpmidid-clap-midi-sink-cli PRIVATE rtpmidid-clap-midi-sink-engine)

if (ENABLE_TESTS AND NOT LIBS_ONLY)
  add_executable(test_clap_midi_sink test_clap_midi_sink.cpp)
  target_link_libraries(test_clap_midi_sink PRIVATE
    rtpmidid-clap-midi-sink-engine
    ${CMAKE_DL_LIBS}
    ${X11_LIBRARIES}
  )
  target_include_directories(test_clap_midi_sink PRIVATE
    ${CMAKE_SOURCE_DIR}/tests
    ${CLAP_INCLUDE_DIRS}
    ${X11_INCLUDE_DIRS}
  )
  target_compile_options(test_clap_midi_sink PRIVATE
    ${CLAP_CFLAGS_OTHER}
    ${X11_CFLAGS_OTHER}
  )
  add_test(NAME test_clap_midi_sink COMMAND ${CMAKE_COMMAND} -E env
    RTPMIDID_CLAP_PLUGIN=$<TARGET_FILE:rtpmidid-clap-midi-sink>
    $<TARGET_FILE:test_clap_midi_sink>)
endif()
