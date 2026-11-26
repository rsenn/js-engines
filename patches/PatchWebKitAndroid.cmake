# PatchWebKitAndroid.cmake: let WebKit's JSCOnly port build on Android (Termux).
# usage: cmake -DSOURCE_DIR=<WebKit checkout> -P PatchWebKitAndroid.cmake
# CMake calls the system "Android", so Source/WTF/wtf/PlatformJSCOnly.cmake
# takes its generic branch: linux/HighPriorityThreads.cpp,
# linux/CurrentProcessMemoryStatus.cpp and android/LoggingAndroid.cpp are not
# built, the linux/ headers jsc.cpp includes are not exported and -llog is
# missing. The original stays as PlatformJSCOnly.cmake.orig; idempotent: a
# second run finds the marker (or the Android block of the old git patch) and
# does nothing. No git needed.

set(_file "${SOURCE_DIR}/Source/WTF/wtf/PlatformJSCOnly.cmake")
if(NOT EXISTS "${_file}")
  message(FATAL_ERROR "PatchWebKitAndroid: ${_file} not found")
endif()

file(READ "${_file}" _text)
if(_text MATCHES "js-engines android patch" OR _text MATCHES "STREQUAL \"Android\"")
  return()
endif()

set(_anchor "list(APPEND WTF_LIBRARIES\n    Threads::Threads\n)\n")
string(FIND "${_text}" "${_anchor}" _pos)
if(_pos EQUAL -1)
  message(FATAL_ERROR "PatchWebKitAndroid: anchor not found in ${_file}")
endif()

set(_block "
# js-engines android patch
if (CMAKE_SYSTEM_NAME STREQUAL \"Android\")
    list(APPEND WTF_SOURCES
        android/LoggingAndroid.cpp
        linux/CurrentProcessMemoryStatus.cpp
        linux/HighPriorityThreads.cpp
    )
    list(APPEND WTF_PUBLIC_HEADERS
        linux/CurrentProcessMemoryStatus.h
        linux/HighPriorityThreads.h
        linux/ProcessMemoryFootprint.h
    )
    list(APPEND WTF_LIBRARIES
        log
    )
endif ()
")

file(COPY_FILE "${_file}" "${_file}.orig")
string(REPLACE "${_anchor}" "${_anchor}${_block}" _text "${_text}")
file(WRITE "${_file}" "${_text}")
