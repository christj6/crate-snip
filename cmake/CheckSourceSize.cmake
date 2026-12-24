cmake_minimum_required(VERSION 3.22)

# Count a class's declaration and implementation together. Limit the scan to
# project sources so installed SDKs, JUCE and generated build files stay out.
set(limit 500)
get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
file(GLOB_RECURSE files RELATIVE "${root}"
    "${root}/src/*" "${root}/tests/*" "${root}/launcher/*" "${root}/cmake/*")
list(APPEND files CMakeLists.txt build.cmd)

foreach(path IN LISTS files)
    if(NOT path MATCHES "\\.(c|cc|cpp|cxx|h|hh|hpp|hxx|inl|ps1|cmd|cmake)$|(^|/)CMakeLists\\.txt$")
        continue()
    endif()

    file(READ "${root}/${path}" content)
    string(REGEX REPLACE "[^\n]+" "" breaks "${content}")
    string(LENGTH "${breaks}" lines)
    if(NOT content STREQUAL "" AND NOT content MATCHES "\n$")
        math(EXPR lines "${lines} + 1")
    endif()

    # Only C++ files share a budget. Scripts count individually.
    string(REGEX REPLACE "\\.(c|cc|cpp|cxx|h|hh|hpp|hxx|inl)$" "" unit "${path}")
    if(NOT DEFINED "total_${unit}")
        set("total_${unit}" 0)
        list(APPEND units "${unit}")
    endif()
    math(EXPR "total_${unit}" "${total_${unit}} + ${lines}")
    list(APPEND "paths_${unit}" "${path}")
endforeach()

foreach(unit IN LISTS units)
    if(total_${unit} GREATER limit)
        list(JOIN "paths_${unit}" " + " names)
        message(SEND_ERROR "${names} has ${total_${unit}} lines (limit ${limit}). Extract a focused class or module.")
    endif()
endforeach()
