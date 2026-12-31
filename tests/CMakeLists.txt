add_executable(test_rtppeer test_rtppeer.cpp test_utils.cpp)
target_link_libraries(test_rtppeer rtpmidid-shared)
target_link_libraries(test_rtppeer ${FMT_LIBRARIES})
add_test(NAME test_rtppeer COMMAND test_rtppeer)

add_executable(test_fuzz test_fuzz.cpp test_utils.cpp)
target_link_libraries(test_fuzz rtpmidid-shared -pthread)
target_link_libraries(test_fuzz ${FMT_LIBRARIES})
add_test(NAME test_fuzz COMMAND test_fuzz)

if (LIBRTPMIDID_ENABLE_JOURNALING)
  add_executable(test_journal test_journal.cpp test_utils.cpp)
  target_link_libraries(test_journal rtpmidid-shared)
  target_link_libraries(test_journal ${FMT_LIBRARIES})
  add_test(NAME test_journal COMMAND test_journal)
endif (LIBRTPMIDID_ENABLE_JOURNALING)

add_executable(test_playout test_playout.cpp)
target_link_libraries(test_playout rtpmidid-shared)
target_link_libraries(test_playout ${FMT_LIBRARIES})
add_test(NAME test_playout COMMAND test_playout)

if (LIBRTPMIDID_ENABLE_JOURNALING)
  add_executable(test_recovery_journal test_recovery_journal.cpp test_utils.cpp)
  target_link_libraries(test_recovery_journal rtpmidid-shared)
  target_link_libraries(test_recovery_journal ${FMT_LIBRARIES})
  add_test(NAME test_recovery_journal COMMAND test_recovery_journal)

  add_executable(test_journal_timer test_journal_timer.cpp test_utils.cpp)
  target_link_libraries(test_journal_timer rtpmidid-shared -pthread)
  target_link_libraries(test_journal_timer ${FMT_LIBRARIES})
  add_test(NAME test_journal_timer COMMAND test_journal_timer)
else (LIBRTPMIDID_ENABLE_JOURNALING)
  add_executable(test_no_journaling test_no_journaling.cpp test_utils.cpp)
  target_link_libraries(test_no_journaling rtpmidid-shared -pthread)
  target_link_libraries(test_no_journaling ${FMT_LIBRARIES})
  add_test(NAME test_no_journaling COMMAND test_no_journaling)
endif (LIBRTPMIDID_ENABLE_JOURNALING)

add_executable(test_rtpserver test_rtpserver.cpp test_utils.cpp)
target_link_libraries(test_rtpserver rtpmidid-shared -pthread)
target_link_libraries(test_rtpserver ${FMT_LIBRARIES})
add_test(NAME test_rtpserver COMMAND test_rtpserver)

add_executable(test_poller test_poller.cpp test_utils.cpp)
target_link_libraries(test_poller rtpmidid-shared -pthread)
target_link_libraries(test_poller ${FMT_LIBRARIES})
add_test(NAME test_poller COMMAND test_poller)


add_executable(test_misc test_misc.cpp test_utils.cpp)
target_link_libraries(test_misc rtpmidid-shared -pthread)
target_link_libraries(test_misc ${FMT_LIBRARIES})
add_test(NAME test_misc COMMAND test_poller)

# add_executable(test_rtpmidid
#     test_rtpmidid.cpp test_utils.cpp
#     ../src/aseq.cpp  ../src/config.cpp ../src/control_socket.cpp ../src/rtpmidid.cpp ../src/stringpp.cpp
# )
# target_link_libraries(test_rtpmidid rtpmidid-shared -pthread)

# target_link_libraries(test_rtpmidid ${AVAHI_LIBRARIES})
# target_include_directories(test_rtpmidid PUBLIC ${AVAHI_INCLUDE_DIRS})
# target_compile_options(test_rtpmidid PUBLIC ${AVAHI_CFLAGS_OTHER})

# target_link_libraries(test_rtpmidid ${FMT_LIBRARIES})
# target_include_directories(test_rtpmidid PUBLIC ${FMT_INCLUDE_DIRS})
# target_compile_options(test_rtpmidid PUBLIC ${FMT_CFLAGS_OTHER})

# target_link_libraries(test_rtpmidid ${ALSA_LIBRARIES})
# target_include_directories(test_rtpmidid PUBLIC ${ALSA_INCLUDE_DIRS})
# target_compile_options(test_rtpmidid PUBLIC ${ALSA_CFLAGS_OTHER})

add_executable(test_signals
    test_signals.cpp
)
target_link_libraries(test_signals -pthread rtpmidid-shared)
target_link_libraries(test_signals ${FMT_LIBRARIES})
add_test(NAME test_signals COMMAND test_signals)


#
# MIDIROUTER
#

if (NOT LIBS_ONLY)
  add_executable(test_midirouter
      test_midirouter.cpp test_utils.cpp
  )
  target_link_libraries(test_midirouter -pthread rtpmidid-shared rtpmidid2-static)
  add_test(NAME test_midirouter COMMAND test_midirouter)
  target_link_libraries(test_midirouter ${ALSA_LIBRARIES})
  target_link_libraries(test_midirouter ${FMT_LIBRARIES})
  target_include_directories(test_midirouter PUBLIC ${ALSA_INCLUDE_DIRS})
  target_compile_options(test_midirouter PUBLIC ${ALSA_CFLAGS_OTHER})
endif (NOT LIBS_ONLY)

#
# MIDIROUTER2
#

if (NOT LIBS_ONLY)
  add_executable(test_midirouter2
      test_midirouter2.cpp test_utils.cpp
  )
  target_link_libraries(test_midirouter2 -pthread rtpmidid-shared rtpmidid2-static)
  add_test(NAME test_midirouter2 COMMAND test_midirouter2)
  target_link_libraries(test_midirouter2 ${ALSA_LIBRARIES})
  target_link_libraries(test_midirouter2 ${FMT_LIBRARIES})
  target_include_directories(test_midirouter2 PUBLIC ${ALSA_INCLUDE_DIRS})
  target_compile_options(test_midirouter2 PUBLIC ${ALSA_CFLAGS_OTHER})
endif (NOT LIBS_ONLY)


# disabled as failing
# add_test(NAME test_rtpmidid COMMAND test_rtpmidid)

#
# RTPCLIENT
#

if (NOT LIBS_ONLY)
    add_executable(test_rtpclient
        test_rtpclient.cpp test_utils.cpp
    )
    target_link_libraries(test_rtpclient -pthread rtpmidid-shared)
    add_test(NAME test_rtpclient COMMAND test_rtpclient)
    target_link_libraries(test_rtpclient ${ALSA_LIBRARIES})
    target_link_libraries(test_rtpclient ${FMT_LIBRARIES})
    target_include_directories(test_rtpclient PUBLIC ${ALSA_INCLUDE_DIRS})
    target_compile_options(test_rtpclient PUBLIC ${ALSA_CFLAGS_OTHER})
endif (NOT LIBS_ONLY)


if (NOT LIBS_ONLY)
    add_executable(test_aseq_names
        test_aseq_names.cpp test_utils.cpp
    )
    target_link_libraries(test_aseq_names -pthread rtpmidid-shared rtpmidid2-static)
    add_test(NAME test_aseq_names COMMAND test_aseq_names)
    target_link_libraries(test_aseq_names ${ALSA_LIBRARIES})
    target_link_libraries(test_aseq_names ${FMT_LIBRARIES})
    target_include_directories(test_aseq_names PUBLIC ${ALSA_INCLUDE_DIRS})
    target_compile_options(test_aseq_names PUBLIC ${ALSA_CFLAGS_OTHER})
endif (NOT LIBS_ONLY)


if (NOT LIBS_ONLY)
    add_executable(test_aseq_sysex
        test_aseq_sysex.cpp test_utils.cpp
    )
    target_link_libraries(test_aseq_sysex -pthread rtpmidid-shared rtpmidid2-static)
    add_test(NAME test_aseq_sysex COMMAND test_aseq_sysex)
    target_link_libraries(test_aseq_sysex ${ALSA_LIBRARIES})
    target_link_libraries(test_aseq_sysex ${FMT_LIBRARIES})
    target_include_directories(test_aseq_sysex PUBLIC ${ALSA_INCLUDE_DIRS})
    target_compile_options(test_aseq_sysex PUBLIC ${ALSA_CFLAGS_OTHER})
endif (NOT LIBS_ONLY)

if (NOT LIBS_ONLY)
    add_executable(test_aseq_timing
        test_aseq_timing.cpp test_utils.cpp
    )
    target_link_libraries(test_aseq_timing -pthread rtpmidid-shared rtpmidid2-static)
    add_test(NAME test_aseq_timing COMMAND test_aseq_timing)
    target_link_libraries(test_aseq_timing ${ALSA_LIBRARIES})
    target_link_libraries(test_aseq_timing ${FMT_LIBRARIES})
    target_include_directories(test_aseq_timing PUBLIC ${ALSA_INCLUDE_DIRS})
    target_compile_options(test_aseq_timing PUBLIC ${ALSA_CFLAGS_OTHER})
endif (NOT LIBS_ONLY)


if (NOT LIBS_ONLY)
    add_executable(test_rawmidi
        test_rawmidi.cpp test_utils.cpp
    )
    target_link_libraries(test_rawmidi -pthread rtpmidid-shared rtpmidid2-static)
    add_test(NAME test_rawmidi COMMAND test_rawmidi)
    target_link_libraries(test_rawmidi ${ALSA_LIBRARIES})
    target_link_libraries(test_rawmidi ${FMT_LIBRARIES})
    target_include_directories(test_rawmidi PUBLIC ${ALSA_INCLUDE_DIRS})
    target_compile_options(test_rawmidi PUBLIC ${ALSA_CFLAGS_OTHER})
endif (NOT LIBS_ONLY)


if (NOT LIBS_ONLY)
    add_executable(test_midinormalizer
        test_midinormalizer.cpp test_utils.cpp
    )
    target_link_libraries(test_midinormalizer -pthread rtpmidid-shared rtpmidid2-static)
    add_test(NAME test_midinormalizer COMMAND test_midinormalizer)
    target_link_libraries(test_midinormalizer ${ALSA_LIBRARIES})
    target_link_libraries(test_midinormalizer ${FMT_LIBRARIES})
    target_include_directories(test_midinormalizer PUBLIC ${ALSA_INCLUDE_DIRS})
    target_compile_options(test_midinormalizer PUBLIC ${ALSA_CFLAGS_OTHER})
endif (NOT LIBS_ONLY)


if (NOT LIBS_ONLY)
    add_executable(test_settings
        test_settings.cpp test_utils.cpp
    )
    target_link_libraries(test_settings -pthread rtpmidid-shared rtpmidid2-static)
    add_test(NAME test_settings COMMAND test_settings)
    target_link_libraries(test_settings ${ALSA_LIBRARIES})
    target_link_libraries(test_settings ${FMT_LIBRARIES})
    target_include_directories(test_settings PUBLIC ${ALSA_INCLUDE_DIRS})
    target_compile_options(test_settings PUBLIC ${ALSA_CFLAGS_OTHER})

    add_executable(test_web
        test_web.cpp
    )
    target_link_libraries(test_web -pthread rtpmidid-shared rtpmidid2-static)
    add_test(NAME test_web COMMAND test_web)
    target_link_libraries(test_web ${ALSA_LIBRARIES})
    target_link_libraries(test_web ${FMT_LIBRARIES})
    target_include_directories(test_web PUBLIC ${ALSA_INCLUDE_DIRS})
    target_compile_options(test_web PUBLIC ${ALSA_CFLAGS_OTHER})

    add_executable(test_devices
        test_devices.cpp test_utils.cpp
    )
    target_link_libraries(test_devices -pthread rtpmidid-shared rtpmidid2-static)
    add_test(NAME test_devices COMMAND test_devices)
    target_link_libraries(test_devices ${ALSA_LIBRARIES})
    target_link_libraries(test_devices ${FMT_LIBRARIES})
    target_include_directories(test_devices PUBLIC ${ALSA_INCLUDE_DIRS})
    target_compile_options(test_devices PUBLIC ${ALSA_CFLAGS_OTHER})

    add_executable(test_command_queue
        test_command_queue.cpp test_utils.cpp
    )
    target_link_libraries(test_command_queue -pthread rtpmidid-shared rtpmidid2-static)
    add_test(NAME test_command_queue COMMAND test_command_queue)
    target_link_libraries(test_command_queue ${ALSA_LIBRARIES})
    target_link_libraries(test_command_queue ${FMT_LIBRARIES})
    target_include_directories(test_command_queue PUBLIC ${ALSA_INCLUDE_DIRS})
    target_compile_options(test_command_queue PUBLIC ${ALSA_CFLAGS_OTHER})
endif (NOT LIBS_ONLY)

add_executable(test_json
    test_json.cpp test_utils.cpp
)
target_link_libraries(test_json -pthread rtpmidid-shared rtpmidid2-static)
add_test(NAME test_json COMMAND test_json)
target_link_libraries(test_json ${ALSA_LIBRARIES})
target_link_libraries(test_json ${FMT_LIBRARIES})
target_include_directories(test_json PUBLIC ${ALSA_INCLUDE_DIRS})
target_compile_options(test_json PUBLIC ${ALSA_CFLAGS_OTHER})

add_test(NAME test_json_generator
    COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/test_json_generator.py)

get_directory_property(JSON_TEST_TARGETS DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                       BUILDSYSTEM_TARGETS)
foreach(json_test_target IN LISTS JSON_TEST_TARGETS)
  if(TARGET ${json_test_target})
    add_dependencies(${json_test_target} rtpmidid_json_generated)
  endif()
endforeach()
