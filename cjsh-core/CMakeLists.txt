# CMakeLists.txt
#
# This file is part of cjsh, CJ's Shell
#
# MIT License
#
# Copyright (c) 2026 Caden Finley
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in all
# copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
# SOFTWARE.

file(
    GLOB_RECURSE CJSH_ALL_CPP
    CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
)

file(
    GLOB_RECURSE CJSH_ALL_HEADERS
    CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.h"
)

set(CJSH_DIALECTS "AUTO" CACHE STRING "Select AUTO, all, or a semicolon-separated list of dialect names")
include("${PROJECT_SOURCE_DIR}/cmake/CJSHDialects.cmake")
set(dialect_inputs ${CJSH_ALL_CPP} ${CJSH_ALL_HEADERS})
cjsh_select_dialects()
list(REMOVE_ITEM dialect_inputs ${CJSH_ALL_CPP} ${CJSH_ALL_HEADERS})
set_property(GLOBAL PROPERTY CJSH_DIALECT_EXCLUSIONS "${dialect_inputs}")
set(CJSH_ENABLED_DIALECTS "${CJSH_ENABLED_DIALECTS}" PARENT_SCOPE)

set(CJSH_MAIN_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/cjsh.cpp")
set(CJSH_CORE_SOURCES ${CJSH_ALL_CPP})
# The tests directory builds each module test as a separate executable.
list(FILTER CJSH_CORE_SOURCES EXCLUDE REGEX "/src/dialect/modules/[^/]+/test_[^/]+[.]cpp$")
list(REMOVE_ITEM CJSH_CORE_SOURCES "${CJSH_MAIN_SOURCE}")

set(CJSH_INCLUDE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_BINARY_DIR}/include")
foreach(header IN LISTS CJSH_ALL_HEADERS)
    get_filename_component(directory "${header}" DIRECTORY)
    list(APPEND CJSH_INCLUDE_DIRS "${directory}")
endforeach()
# Keep module headers private. A module can use the same file names as another module.
list(FILTER CJSH_INCLUDE_DIRS EXCLUDE REGEX "/src/dialect/modules(/|$)")
list(REMOVE_DUPLICATES CJSH_INCLUDE_DIRS)
list(SORT CJSH_INCLUDE_DIRS)

add_library(cjsh_core STATIC)
target_sources(cjsh_core PRIVATE ${CJSH_CORE_SOURCES} ${CJSH_ALL_HEADERS})
# Limit volatile build metadata (timestamp and git hash) to version_command.cpp
# so other translation units keep identical compile commands across commits and worktrees.
get_target_property(_cjsh_metadata_defs cjsh_build_metadata INTERFACE_COMPILE_DEFINITIONS)
if(_cjsh_metadata_defs)
    set_source_files_properties(
        "${CMAKE_CURRENT_SOURCE_DIR}/src/builtin/version_command.cpp"
        PROPERTIES COMPILE_DEFINITIONS "${_cjsh_metadata_defs}"
    )
endif()
target_include_directories(cjsh_core PUBLIC ${CJSH_INCLUDE_DIRS})
target_link_libraries(cjsh_core PUBLIC cjsh_build_settings cjsh_isocline)
if(CJSH_BUILD_FUZZERS)
    # Instrument the implementation, not only the driver. The fuzzer executable
    # supplies libFuzzer's main; regular executables retain their own entry point.
    target_compile_options(cjsh_core PRIVATE -fsanitize=fuzzer-no-link)
endif()
cjsh_link_libatomic_if_needed(cjsh_core)
set_target_properties(
    cjsh_core
    PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED YES
        CXX_EXTENSIONS NO
)

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9)
    target_link_libraries(cjsh_core PUBLIC stdc++fs)
endif()

add_executable(cjsh "${CJSH_MAIN_SOURCE}")
if(CMAKE_BUILD_TYPE STREQUAL "Coverage")
    # Keep the build directory out of shared coverage flags so other translation units hit
    # ccache across worktrees. Set the fallback profile path only on cjsh.cpp so tests that
    # clear their environment still write profiles into this build tree.
    set_source_files_properties(
        "${CJSH_MAIN_SOURCE}"
        PROPERTIES
            COMPILE_OPTIONS "-fprofile-instr-generate=${PROJECT_BINARY_DIR}/profiles/%m%c.profraw"
    )
endif()
target_link_libraries(cjsh PRIVATE cjsh_core)
target_include_directories(cjsh PRIVATE ${CJSH_INCLUDE_DIRS})
set_target_properties(cjsh PROPERTIES OUTPUT_NAME "cjsh")

if(CJSH_STATIC_LINK)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
        message(FATAL_ERROR "CJSH_STATIC_LINK is currently supported only on Linux")
    endif()
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang)$")
        message(FATAL_ERROR "CJSH_STATIC_LINK requires a GNU-compatible linker")
    endif()
    target_link_options(cjsh PRIVATE -static)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang)$")
    # A shared libstdc++ doubles startup time and routes each string call through the PLT.
    # Sanitizer builds keep the shared runtime that their interceptors expect.
    target_link_options(cjsh PRIVATE "$<$<NOT:$<CONFIG:Debug>>:-static-libstdc++;-static-libgcc>")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    # The macOS linker omits the ad hoc signature on Intel by default.
    # Linkers from before macOS 11 reject the option, and those systems run unsigned binaries.
    include(CheckLinkerFlag)
    check_linker_flag(CXX "LINKER:-adhoc_codesign" CJSH_HAVE_ADHOC_CODESIGN)
    if(CJSH_HAVE_ADHOC_CODESIGN)
        target_link_options(cjsh PRIVATE "LINKER:-adhoc_codesign")
    endif()
endif()

if(CJSH_STRIP_BINARY)
    cjsh_enable_binary_stripping(cjsh)
endif()

include(GNUInstallDirs)
install(TARGETS cjsh RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(
    FILES "${PROJECT_SOURCE_DIR}/docs/man/cjsh.1"
    DESTINATION "${CMAKE_INSTALL_MANDIR}/man1"
    COMPONENT documentation
)
install(
    FILES "${PROJECT_SOURCE_DIR}/LICENSE" "${PROJECT_SOURCE_DIR}/THIRD_PARTY_NOTICES"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/cjsh"
    COMPONENT licenses
)
