# CMakeLists.txt
#
# This file is part of cjsh, CJ's Shell
#
# MIT License
#
# Copyright (c) 2027 Caden Finley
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

if(NOT BUILD_TESTING)
    return()
endif()

# Keep test executables and helper libraries together in the build's tests directory.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
if(CMAKE_CONFIGURATION_TYPES)
    foreach(_cfg ${CMAKE_CONFIGURATION_TYPES})
        string(TOUPPER "${_cfg}" _cfg_upper)
        set("CMAKE_RUNTIME_OUTPUT_DIRECTORY_${_cfg_upper}" "${CMAKE_BINARY_DIR}/tests")
        set("CMAKE_LIBRARY_OUTPUT_DIRECTORY_${_cfg_upper}" "${CMAKE_BINARY_DIR}/tests")
    endforeach()
endif()

option(CJSH_REQUIRE_CONFORMANCE "Require the external conformance suites for testing" OFF)
find_package(Python3 COMPONENTS Interpreter QUIET)

# Print the individual counts after CTest's suite-level summary, including when
# invoked directly or through a test preset.
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/runner/CTestCustom.cmake.in"
    "${CMAKE_BINARY_DIR}/CTestCustom.cmake"
    @ONLY
)

# Isolate both stdin and /dev/tty: job-control tests can reopen the controlling
# terminal even when stdin is redirected. Interactive tests create their own PTYs.
add_executable(cjsh_test_runner "${CMAKE_CURRENT_SOURCE_DIR}/runner/run_test.c")

function(cjsh_add_test)
    cmake_parse_arguments(PARSE_ARGV 0 test "" "NAME" "COMMAND")
    list(POP_FRONT test_COMMAND executable)
    if(TARGET "${executable}")
        set(executable "$<TARGET_FILE:${executable}>")
    endif()
    add_test(
        NAME "${test_NAME}"
        COMMAND cjsh_test_runner "${executable}" ${test_COMMAND}
    )
    # Without a limit, one test that hangs uses the time of the whole CI job and prints nothing.
    set_tests_properties("${test_NAME}" PROPERTIES TIMEOUT 1200)
endfunction()

if(CJSH_HAVE_ADHOC_CODESIGN)
    cjsh_add_test(
        NAME macos_code_signature
        COMMAND /usr/bin/codesign --verify --strict --all-architectures "$<TARGET_FILE:cjsh>"
    )
endif()

# Compile the driver in normal builds too so formatting/static-analysis coverage
# includes it. Only explicit fuzz builds link the libFuzzer runtime and main.
foreach(fuzzer IN ITEMS parser validation exec pattern)
    add_library(${fuzzer}_fuzz_driver OBJECT "${CMAKE_CURRENT_SOURCE_DIR}/fuzz/${fuzzer}_fuzzer.cpp")
    target_link_libraries(${fuzzer}_fuzz_driver PRIVATE cjsh_core)
    if(CJSH_BUILD_FUZZERS)
        target_compile_options(${fuzzer}_fuzz_driver PRIVATE -fsanitize=fuzzer-no-link)
        add_executable(${fuzzer}_fuzzer $<TARGET_OBJECTS:${fuzzer}_fuzz_driver>)
        target_link_libraries(${fuzzer}_fuzzer PRIVATE cjsh_core)
        target_link_options(${fuzzer}_fuzzer PRIVATE -fsanitize=fuzzer)
    endif()
endforeach()

function(cjsh_add_module_script module name script)
    cjsh_add_test(NAME "${name}"
        COMMAND "${Python3_EXECUTABLE}" -B "${script}" $<TARGET_FILE:cjsh> ${ARGN})
    set_tests_properties("${name}" PROPERTIES LABELS "${module}" SKIP_RETURN_CODE 77
        ENVIRONMENT "CJSH_TEST_SANITIZERS=$<OR:$<CONFIG:Debug>,$<BOOL:${CJSH_ENABLE_UBSAN}>>")
endfunction()

# Exercise the selected modules before registering fixtures that require the full distribution.
foreach(module IN LISTS CJSH_ENABLED_DIALECTS)
    set(module_dir "${CMAKE_CURRENT_SOURCE_DIR}/../cjsh-core/src/dialect/modules/${module}")
    file(GLOB module_tests CONFIGURE_DEPENDS "${module_dir}/test_*.cpp" "${module_dir}/test_*.py")
    file(GLOB group_files CONFIGURE_DEPENDS "${module_dir}/test_*.groups")
    foreach(test_file IN LISTS module_tests)
        get_filename_component(suite "${test_file}" NAME_WE)
        string(REGEX REPLACE "^test_" "" suite "${suite}")
        set(test_name "${module}.${suite}")
        if(test_file MATCHES "[.]cpp$")
            set(target "cjsh_test_${module}_${suite}")
            add_executable("${target}" "${test_file}")
            target_include_directories("${target}" PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/core")
            target_link_libraries("${target}" PRIVATE cjsh_core)
            cjsh_add_test(NAME "${test_name}" COMMAND "${target}")
            set_tests_properties("${test_name}" PROPERTIES LABELS "${module};unit")
        elseif(Python3_Interpreter_FOUND)
            get_filename_component(test_dir "${test_file}" DIRECTORY)
            set(group_file "${test_dir}/test_${suite}.groups")
            if(NOT group_file IN_LIST group_files)
                cjsh_add_module_script("${module}" "${test_name}" "${test_file}")
                continue()
            endif()
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${group_file}")
            file(STRINGS "${group_file}" groups)
            if("${groups}" STREQUAL "")
                message(FATAL_ERROR "Add at least one test group to ${group_file}.")
            endif()
            foreach(group IN LISTS groups)
                if(NOT group MATCHES "^[a-zA-Z0-9_-]+$")
                    message(FATAL_ERROR "Invalid test group '${group}' in ${group_file}.")
                endif()
                # Expand names such as COMMAND after cjsh_add_test parses its keywords.
                cjsh_add_module_script("${module}" "${test_name}.${group}" "${test_file}" "$<1:${group}>")
                set_tests_properties("${test_name}.${group}" PROPERTIES COST 150)
            endforeach()
        endif()
    endforeach()
endforeach()

if(Python3_Interpreter_FOUND)
    cjsh_add_test(NAME scoped_dialect.core
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_scoped_dialects.py"
                $<TARGET_FILE:cjsh> ${CJSH_ENABLED_DIALECTS})
    if("cjsh" IN_LIST CJSH_ENABLED_DIALECTS)
        cjsh_add_test(NAME native.recorded
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_recorded_cases.py"
                    $<TARGET_FILE:cjsh> "${CMAKE_CURRENT_SOURCE_DIR}/bash/cjsh_cases.txt")
    endif()
    if("posix" IN_LIST CJSH_ENABLED_DIALECTS)
        foreach(category core expansion errors restrictions builtins invocation)
            cjsh_add_test(NAME posix.${category}
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/posix/test_posix_mode.py"
                        $<TARGET_FILE:cjsh> "${category}")
            set_tests_properties(posix.${category} PROPERTIES LABELS "posix")
        endforeach()
        cjsh_add_test(NAME posix.interactive
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/posix/test_posix_interactive.py"
                    "$<TARGET_FILE:cjsh>")
        set_tests_properties(posix.interactive PROPERTIES LABELS "posix")
    endif()
    if("bash" IN_LIST CJSH_ENABLED_DIALECTS AND "posix" IN_LIST CJSH_ENABLED_DIALECTS)
        cjsh_add_test(NAME bash.differential
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/bash/test_bash_mode.py"
                    $<TARGET_FILE:cjsh>)
        set_tests_properties(bash.differential PROPERTIES SKIP_RETURN_CODE 77 LABELS "bash")
        cjsh_add_test(NAME bash.recorded
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_recorded_cases.py"
                    $<TARGET_FILE:cjsh> "${CMAKE_CURRENT_SOURCE_DIR}/bash/bash_cases.txt" --dialect bash)
        set_tests_properties(bash.recorded PROPERTIES LABELS "bash")
        foreach(plugin hooks starship oh-my-posh zoxide starship+zoxide oh-my-posh+zoxide)
            cjsh_add_test(NAME bash.${plugin}
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/bash/test_bash_plugins.py"
                        $<TARGET_FILE:cjsh> "${plugin}")
            set_tests_properties(bash.${plugin} PROPERTIES SKIP_RETURN_CODE 77 LABELS "bash")
        endforeach()
    endif()
    if(UNIX AND "bash" IN_LIST CJSH_ENABLED_DIALECTS)
        cjsh_add_test(NAME bash.readline_interactive
            COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/bash/test_bash_readline_interactive.py"
                    $<TARGET_FILE:cjsh>)
        set_tests_properties(bash.readline_interactive PROPERTIES
            LABELS "bash"
            ENVIRONMENT "TERM=xterm-256color")
    endif()

    if(UNIX AND "zsh" IN_LIST CJSH_ENABLED_DIALECTS)
        foreach(plugin atuin starship zoxide fzf oh-my-posh direnv
                       atuin.picker fzf.picker zoxide.picker)
            cjsh_add_test(NAME zsh.${plugin}
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/zsh/test_zsh_plugins.py"
                        $<TARGET_FILE:cjsh> "${plugin}")
            set_tests_properties(zsh.${plugin} PROPERTIES SKIP_RETURN_CODE 77 LABELS "zsh"
                ENVIRONMENT "TERM=xterm-256color")
        endforeach()
        cjsh_add_test(NAME zsh.completion
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/zsh/test_zsh_completion.py"
                    $<TARGET_FILE:cjsh>)
        set_tests_properties(zsh.completion PROPERTIES LABELS "zsh" ENVIRONMENT "TERM=xterm-256color")
        cjsh_add_test(NAME zsh.history
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/zsh/test_zsh_history.py"
                    $<TARGET_FILE:cjsh>)
        set_tests_properties(zsh.history PROPERTIES LABELS "zsh" ENVIRONMENT "TERM=xterm-256color")
        cjsh_add_test(NAME zsh.widgets
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/zsh/test_zsh_widgets.py"
                    $<TARGET_FILE:cjsh>)
        set_tests_properties(zsh.widgets PROPERTIES LABELS "zsh" ENVIRONMENT "TERM=xterm-256color")
        cjsh_add_test(NAME zsh.prompts
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/zsh/test_zsh_prompts.py"
                    $<TARGET_FILE:cjsh>)
        set_tests_properties(zsh.prompts PROPERTIES LABELS "zsh" ENVIRONMENT "TERM=xterm-256color")
        cjsh_add_test(NAME zsh.hooks
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/zsh/test_zsh_hooks.py"
                    $<TARGET_FILE:cjsh>)
        set_tests_properties(zsh.hooks PROPERTIES LABELS "zsh" ENVIRONMENT "TERM=xterm-256color")
        cjsh_add_test(NAME zsh.traps
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/zsh/test_zsh_traps.py"
                    $<TARGET_FILE:cjsh>)
        set_tests_properties(zsh.traps PROPERTIES LABELS "zsh" ENVIRONMENT "TERM=xterm-256color")
    endif()
endif()

# These tests use the editor or the build system independently of the selected dialects.
add_executable(isocline_behavior_tests "${CMAKE_CURRENT_SOURCE_DIR}/isocline/test_isocline_behavior.c")
target_link_libraries(isocline_behavior_tests PRIVATE cjsh_isocline)

add_executable(isocline_optimization_tests "${CMAKE_CURRENT_SOURCE_DIR}/isocline/test_isocline_optimizations.c")
target_link_libraries(isocline_optimization_tests PRIVATE cjsh_isocline)

add_executable(isocline_allocation_tests "${CMAKE_CURRENT_SOURCE_DIR}/isocline/test_allocation_failures.c")
target_link_libraries(isocline_allocation_tests PRIVATE cjsh_isocline Threads::Threads)

add_executable(isocline_pty_driver "${CMAKE_CURRENT_SOURCE_DIR}/isocline/isocline_pty_driver.c")
target_link_libraries(isocline_pty_driver PRIVATE cjsh_isocline Threads::Threads)

if(UNIX)
    add_executable(history_concurrency_driver "${CMAKE_CURRENT_SOURCE_DIR}/isocline/history_concurrency_driver.c")
    target_link_libraries(history_concurrency_driver PRIVATE cjsh_isocline)
    add_executable(terminal_contract_driver "${CMAKE_CURRENT_SOURCE_DIR}/isocline/terminal_contract_driver.c")
    target_link_libraries(terminal_contract_driver PRIVATE cjsh_isocline)
endif()

foreach(suite IN ITEMS
        isocline_behavior_tests
        isocline_optimization_tests
        isocline_allocation_tests)
    cjsh_add_test(NAME "${suite}" COMMAND "${suite}")
    set_tests_properties("${suite}" PROPERTIES LABELS "unit")
endforeach()

# The allocation suite drives the editor through a PTY, even on a host with TERM=dumb.
set_property(TEST isocline_allocation_tests APPEND PROPERTY ENVIRONMENT "TERM=xterm-256color")

if(Python3_Interpreter_FOUND)
    if(UNIX)
        cjsh_add_test(NAME history_concurrency_tests
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/isocline/test_history_concurrency.py"
                    $<TARGET_FILE:history_concurrency_driver>)
        cjsh_add_test(
            NAME isocline_terminal_contract_tests
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/isocline/test_terminal_contract.py"
                    $<TARGET_FILE:terminal_contract_driver>
        )
    endif()
    # The PTY cases mostly wait for output, so six parts run in parallel.
    # Keep the count equal to len(PARTS) in test_isocline_pty.py. The script rejects another count.
    set(_pty_parts 6)
    set(_pty_tests)
    foreach(_part RANGE 1 ${_pty_parts})
        cjsh_add_test(
            NAME isocline_pty_integration_tests.${_part}
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/isocline/test_isocline_pty.py"
                    $<TARGET_FILE:isocline_pty_driver> ${_part}/${_pty_parts}
        )
        set_tests_properties(isocline_pty_integration_tests.${_part} PROPERTIES COST 40)
        list(APPEND _pty_tests isocline_pty_integration_tests.${_part})
    endforeach()

    cjsh_add_test(
        NAME isocline_optimization_pty_tests
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/isocline/test_isocline_optimizations.py"
                $<TARGET_FILE:isocline_pty_driver>
    )

    cjsh_add_test(
        NAME isocline_menu_scrollbar_tests
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/isocline/test_menu_scrollbars.py"
                $<TARGET_FILE:isocline_pty_driver>
    )

    cjsh_add_test(
        NAME isocline_input_scrollbar_tests
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/isocline/test_input_scrollbars.py"
                $<TARGET_FILE:isocline_pty_driver>
    )

    cjsh_add_test(
        NAME build_system_configuration_tests
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/build_system/test_build_system.py"
                "${CMAKE_SOURCE_DIR}"
    )
    set_tests_properties(build_system_configuration_tests PROPERTIES PROCESSORS 4)

    # These suites require the control sequences that TERM=dumb disables.
    set_tests_properties(
        ${_pty_tests} isocline_optimization_pty_tests
        isocline_menu_scrollbar_tests isocline_input_scrollbar_tests
        PROPERTIES ENVIRONMENT "TERM=xterm-256color"
    )
endif()

if(UNIX)
    add_library(slow_path_injector SHARED core/slow_path_injector.c)
    target_link_libraries(slow_path_injector PRIVATE ${CMAKE_DL_LIBS})
    add_library(startup_policy_injector SHARED "${CMAKE_CURRENT_SOURCE_DIR}/core/startup_policy_injector.c")
    target_link_libraries(startup_policy_injector PRIVATE ${CMAKE_DL_LIBS})
    set_target_properties(startup_policy_injector PROPERTIES PREFIX "")
    add_executable(lifecycle_probe "${CMAKE_CURRENT_SOURCE_DIR}/core/lifecycle_probe.c")
    add_library(
        fg_terminal_race_injector
        SHARED
        "${CMAKE_CURRENT_SOURCE_DIR}/core/fg_terminal_race_injector.c"
    )
    set_target_properties(fg_terminal_race_injector PROPERTIES PREFIX "")
    # Only the macOS test uses this injector. The libraries of Linux use other names for some of the
    # functions that it replaces. Linux builds it for the linter.
    add_library(syscall_fault_injector SHARED "${CMAKE_CURRENT_SOURCE_DIR}/core/syscall_fault_injector.c")
    set_target_properties(syscall_fault_injector PROPERTIES PREFIX "")
endif()

# These fixtures switch among the four built-in profiles.
set(mixed_dialects TRUE)
foreach(required IN ITEMS cjsh posix bash zsh)
    if(NOT required IN_LIST CJSH_ENABLED_DIALECTS)
        set(mixed_dialects FALSE)
    endif()
endforeach()

function(cjsh_add_mixed_fixture name)
    cmake_parse_arguments(PARSE_ARGV 1 fixture "PROBE" "" "")
    if(NOT mixed_dialects)
        foreach(source IN LISTS fixture_UNPARSED_ARGUMENTS)
            set_property(GLOBAL APPEND PROPERTY CJSH_DIALECT_EXCLUSIONS "${CMAKE_CURRENT_SOURCE_DIR}/${source}")
        endforeach()
        return()
    endif()
    add_executable(${name} ${fixture_UNPARSED_ARGUMENTS})
    target_link_libraries(${name} PRIVATE cjsh_core)
    if(NOT fixture_PROBE)
        cjsh_add_test(NAME "${name}" COMMAND "${name}")
        set_tests_properties("${name}" PROPERTIES LABELS "unit")
    endif()
endfunction()

cjsh_add_mixed_fixture(
    completion_tests
    completions/test_completions.cpp
    completions/test_completion_globals.cpp
)
cjsh_add_mixed_fixture(syntax_highlighting_tests highlighter/test_syntax_highlighting.cpp)
cjsh_add_mixed_fixture(history_expansion_tests test_history_expansion.cpp)
cjsh_add_mixed_fixture(agent_mode_tests core/test_agent_mode.cpp)
cjsh_add_mixed_fixture(function_syntax_tests core/test_function_syntax.cpp)
cjsh_add_mixed_fixture(loop_syntax_tests core/test_loop_syntax.cpp)
cjsh_add_mixed_fixture(system_paths_tests core/test_system_paths.cpp)
cjsh_add_mixed_fixture(file_snapshot_tests core/test_file_snapshot.cpp)
cjsh_add_mixed_fixture(command_lookup_tests core/test_command_lookup.cpp)
cjsh_add_mixed_fixture(variable_lookup_tests core/test_variable_lookup.cpp)
cjsh_add_mixed_fixture(validation_token_tests core/test_validation_tokens.cpp)
cjsh_add_mixed_fixture(pattern_endpoint_tests core/test_pattern_endpoints.cpp)
cjsh_add_mixed_fixture(syntax_parser_tests core/test_syntax_parser.cpp)
cjsh_add_mixed_fixture(arithmetic_expansion_tests core/test_arithmetic_expansion.cpp)
cjsh_add_mixed_fixture(builtin_option_tests core/test_builtin_options.cpp)
cjsh_add_mixed_fixture(executor_tests core/test_executor.cpp)
cjsh_add_mixed_fixture(parameter_expansion_tests core/test_parameter_expansion.cpp)
cjsh_add_mixed_fixture(utility_function_tests core/test_utility_functions.cpp)
cjsh_add_mixed_fixture(syntax_validation_probe PROBE core/syntax_validation_probe.cpp)
if(Python3_Interpreter_FOUND)
    cjsh_add_mixed_fixture(parser_shadow_probe PROBE rebuild/parser_shadow_probe.cpp)
endif()
if(NOT mixed_dialects)
    return()
endif()

set(_cjsh_sanitizer_build FALSE)
if(CMAKE_BUILD_TYPE STREQUAL "Debug" OR CJSH_ENABLE_UBSAN)
    set(_cjsh_sanitizer_build TRUE)
endif()

# Register shell files individually so CTest can schedule them with --parallel.
file(GLOB CJSH_SHELL_TEST_SCRIPTS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shell/test_*.sh")
foreach(test_script IN LISTS CJSH_SHELL_TEST_SCRIPTS)
    get_filename_component(test_name "${test_script}" NAME_WE)
    set(test_work_dir "${CMAKE_CURRENT_BINARY_DIR}/shell/${test_name}")
    set(test_tmp_dir "${test_work_dir}/tmp")
    file(MAKE_DIRECTORY "${test_tmp_dir}")
    cjsh_add_test(
        NAME "shell.${test_name}"
        COMMAND sh "${test_script}" $<TARGET_FILE:cjsh>
    )
    set_tests_properties(
        "shell.${test_name}"
        PROPERTIES
            LABELS "shell"
            WORKING_DIRECTORY "${test_work_dir}"
            ENVIRONMENT "CJSH=$<TARGET_FILE:cjsh>;CJSH_PATH=$<TARGET_FILE:cjsh>;SHELL_TO_TEST=$<TARGET_FILE:cjsh>;TMPDIR=${test_tmp_dir}"
    )

    # Timing checks need an idle runner in non-sanitizer builds.
    if(test_name MATCHES "performance")
        if(NOT _cjsh_sanitizer_build AND NOT test_name STREQUAL "test_performance_commands")
            set_tests_properties("shell.${test_name}" PROPERTIES RUN_SERIAL TRUE)
        endif()
        set_property(TEST "shell.${test_name}" APPEND PROPERTY LABELS "timing")
    endif()
endforeach()

# Regressions exercise loop termination as well as status propagation.
set_tests_properties(shell.test_control_flow_status PROPERTIES TIMEOUT 120)
# This suite runs its cases in parallel, one per online CPU.
set_tests_properties(shell.test_script_control_flow PROPERTIES PROCESSORS 4)
# Normally about 35 seconds; each cjsh in it also has a 120-second watchdog.
set_tests_properties(shell.test_tree_execution PROPERTIES TIMEOUT 600)

# Sanitizer runtimes add memory and time overhead unrelated to the release budgets.
set_property(
    TEST shell.test_performance_advanced shell.test_expansion_performance
    APPEND PROPERTY ENVIRONMENT
    "CJSH_TEST_SANITIZERS=$<OR:$<CONFIG:Debug>,$<BOOL:${CJSH_ENABLE_UBSAN}>>"
)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set_property(
        TEST shell.test_process_management APPEND PROPERTY ENVIRONMENT
        "CJSH_TEST_SANITIZERS=$<OR:$<CONFIG:Debug>,$<BOOL:${CJSH_ENABLE_UBSAN}>>"
    )
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set_property(
        TEST executor_tests shell.test_printf_comprehensive APPEND PROPERTY ENVIRONMENT
        "CJSH_TEST_SANITIZERS=$<OR:$<CONFIG:Debug>,$<BOOL:${CJSH_ENABLE_UBSAN}>>"
    )
endif()

# Run timing suites in isolation when release or coverage ratchets measure them.
if(NOT _cjsh_sanitizer_build)
    set_tests_properties(
        shell.test_tree_execution syntax_parser_tests validation_token_tests pattern_endpoint_tests
        arithmetic_expansion_tests builtin_option_tests executor_tests parameter_expansion_tests
        utility_function_tests variable_lookup_tests
        PROPERTIES RUN_SERIAL TRUE
    )
endif()
foreach(_timing_suite IN ITEMS
        syntax_parser_tests validation_token_tests pattern_endpoint_tests
        arithmetic_expansion_tests builtin_option_tests executor_tests parameter_expansion_tests
        utility_function_tests variable_lookup_tests)
    set_property(TEST "${_timing_suite}" APPEND PROPERTY LABELS "timing")
endforeach()

cjsh_add_test(
    NAME parser_multiline_acceptance_tests
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/rebuild/test_multiline_command_substitution.sh"
            $<TARGET_FILE:cjsh> --ratchet
)
set_tests_properties(parser_multiline_acceptance_tests PROPERTIES TIMEOUT 30)
cjsh_add_test(
    NAME parser_multiline_parse_tests
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/rebuild/test_multiline_command_substitution.sh"
            $<TARGET_FILE:cjsh> --parse
)
set_tests_properties(parser_multiline_parse_tests PROPERTIES TIMEOUT 30)

if(Python3_Interpreter_FOUND)
    target_include_directories(parser_shadow_probe PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/core")
    cjsh_add_test(
        NAME syntax_tree_input_tests
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/rebuild/test_parser_shadow.py"
                $<TARGET_FILE:parser_shadow_probe>
    )

    cjsh_add_test(
        NAME ci_workflow_tests
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tooling/test_ci.py"
    )
    cjsh_add_test(
        NAME copyright_year_tests
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tooling/test_copyright_year.py"
    )
    cjsh_add_test(
        NAME lint_tooling_tests
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tooling/test_lint.py"
    )
    cjsh_add_test(
        NAME release_notice_tests
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tooling/test_release_notices.py"
    )
    cjsh_add_test(
        NAME release_timing_ratchet_tests
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tooling/test_release_timing_ratchet.py"
    )
    cjsh_add_test(
        NAME release_version_tests
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tooling/test_release_version.py"
    )
    cjsh_add_test(
        NAME shell_isolation_tests
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tooling/test_shell_isolation.py"
    )
    cjsh_add_test(
        NAME oils_runner_tests
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tooling/test_oils_runner.py"
    )
    set_tests_properties(ci_workflow_tests copyright_year_tests lint_tooling_tests
                         release_notice_tests release_timing_ratchet_tests release_version_tests
                         shell_isolation_tests oils_runner_tests
                         PROPERTIES LABELS "tooling")

    cjsh_add_test(NAME dialect.recorded
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_recorded_cases.py"
                $<TARGET_FILE:cjsh> "${CMAKE_CURRENT_SOURCE_DIR}/bash/mixed_cases.txt")
    foreach(group IN ITEMS runtime command file stdin eval dot)
        cjsh_add_test(NAME shell_dialect_tests.${group}
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_shell_dialect.py"
                    $<TARGET_FILE:cjsh> ${group} ${CJSH_ENABLED_DIALECTS})
        set_tests_properties(shell_dialect_tests.${group} PROPERTIES COST 200)
    endforeach()
    set_tests_properties(shell_dialect_tests.runtime PROPERTIES COST 45)
    if(UNIX)
        foreach(scoped_group hooks starship+zoxide_bash oh-my-posh+zoxide_bash zoxide_posix fzf)
            cjsh_add_test(NAME scoped_dialect.${scoped_group}
                COMMAND "${Python3_EXECUTABLE}"
                        "${CMAKE_CURRENT_SOURCE_DIR}/core/test_scoped_dialect_plugins.py"
                        $<TARGET_FILE:cjsh> "${scoped_group}")
            set_tests_properties(scoped_dialect.${scoped_group} PROPERTIES
                SKIP_RETURN_CODE 77
                ENVIRONMENT "TERM=xterm-256color")
        endforeach()
    endif()
    string(JOIN "," benchmark_dialects ${CJSH_ENABLED_DIALECTS})
    cjsh_add_test(NAME time_test_dialect_tests
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_time_test_binaries.py"
                $<TARGET_FILE:cjsh> "--dialects=${benchmark_dialects}")
    set_tests_properties(time_test_dialect_tests PROPERTIES RUN_SERIAL TRUE LABELS "timing")
    set_property(
        TEST time_test_dialect_tests APPEND PROPERTY ENVIRONMENT
        "CJSH_TEST_SANITIZERS=$<OR:$<CONFIG:Debug>,$<BOOL:${CJSH_ENABLE_UBSAN}>>"
    )
    cjsh_add_test(NAME syntax_regression_tests
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_syntax_regressions.py"
                $<TARGET_FILE:cjsh> $<TARGET_FILE:syntax_validation_probe>)
    if(UNIX)
        cjsh_add_test(NAME directory_history_tests
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_directory_history.py"
                    $<TARGET_FILE:cjsh>)
        cjsh_add_test(NAME history_expansion_interactive_tests
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_history_expansion_interactive.py"
                    $<TARGET_FILE:cjsh>)
        cjsh_add_test(NAME batch2_interactive_tests
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_batch2_interactive.py"
                    $<TARGET_FILE:cjsh>)
        cjsh_add_test(NAME editor_session_interactive_tests
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_editor_session_interactive.py"
                    $<TARGET_FILE:cjsh>)
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            # GCC loads ASan as a shared library. It must precede the test injector.
            set(prompt_preload "")
            if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
                execute_process(COMMAND "${CMAKE_CXX_COMPILER}" -print-file-name=libasan.so
                    OUTPUT_VARIABLE asan_library OUTPUT_STRIP_TRAILING_WHITESPACE)
                set(prompt_preload "${asan_library}:")
            endif()
            cjsh_add_test(NAME prompt_path_tests
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_prompt_path.py"
                        $<TARGET_FILE:cjsh> "${prompt_preload}$<TARGET_FILE:slow_path_injector>")
        endif()
        cjsh_add_test(NAME batch2_startup_tests
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_batch2_startup.py"
                    $<TARGET_FILE:cjsh> $<TARGET_FILE:startup_policy_injector>)
        cjsh_add_test(NAME startup_interrupt_tests
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_startup_interrupt.py"
                    $<TARGET_FILE:cjsh>)
    endif()
    if(UNIX)
        cjsh_add_test(
            NAME terminal_selection_tests
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_terminal_selection.py"
                    $<TARGET_FILE:cjsh>
        )
        cjsh_add_test(
            NAME shell_lifecycle_tests
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_shell_lifecycle.py"
                    $<TARGET_FILE:cjsh> $<TARGET_FILE:lifecycle_probe>
        )
        cjsh_add_test(
            NAME control_flow_interactive_tests
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_control_flow_interactive.py"
                    $<TARGET_FILE:cjsh>
        )
    endif()
    cjsh_add_test(
        NAME read_file_position_tests
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_read_file_position.py"
                $<TARGET_FILE:cjsh>
    )
    cjsh_add_test(
        NAME child_signal_startup_tests
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_child_signal_startup.py"
                $<TARGET_FILE:cjsh>
    )
    cjsh_add_test(
        NAME execution_jobs_signals_tests
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_execution_jobs_signals.py"
                $<TARGET_FILE:cjsh>
    )

    cjsh_add_test(
        NAME interactive_shutdown_hangup_tests
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_interactive_shutdown.py"
                $<TARGET_FILE:cjsh>
    )

    set_tests_properties(interactive_shutdown_hangup_tests PROPERTIES ENVIRONMENT "TERM=xterm-256color")

    cjsh_add_test(
        NAME agent_mode_interactive_tests
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_agent_mode_interactive.py"
                $<TARGET_FILE:cjsh>
    )

    cjsh_add_test(
        NAME browser_interactive_tests
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_browser_interactive.py"
                $<TARGET_FILE:cjsh>
    )

    if(UNIX)
        cjsh_add_test(
            NAME completion_auto_menu_integration_tests
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_completion_auto_menu.py"
                    $<TARGET_FILE:cjsh>
        )
        cjsh_add_test(
            NAME completion_round_trip_tests
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_completion_round_trip.py"
                    $<TARGET_FILE:cjsh>
        )
        cjsh_add_test(
            NAME completion_latency_tests
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_completion_latency.py"
                    $<TARGET_FILE:cjsh>
        )
        # Timing checks need an idle runner. Sanitizer builds check only process counts.
        set_tests_properties(completion_latency_tests PROPERTIES
            LABELS "timing"
            ENVIRONMENT "CJSH_TEST_SANITIZERS=$<OR:$<CONFIG:Debug>,$<BOOL:${CJSH_ENABLE_UBSAN}>>"
        )
        if(NOT _cjsh_sanitizer_build)
            set_tests_properties(completion_latency_tests PROPERTIES RUN_SERIAL TRUE)
        endif()
        cjsh_add_test(
            NAME history_file_size_tests
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_history_file_size.py"
                    $<TARGET_FILE:cjsh>
        )
        cjsh_add_test(
            NAME history_long_directory_tests
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_history_long_directories.py"
                    $<TARGET_FILE:cjsh>
        )
        cjsh_add_test(
            NAME editor_control_byte_tests
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_editor_control_bytes.py"
                    $<TARGET_FILE:cjsh>
        )
        cjsh_add_test(
            NAME idle_hook_interactive_tests
            COMMAND
                "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/core/test_idle_hook_interactive.py"
                $<TARGET_FILE:cjsh>
        )
        cjsh_add_test(
            NAME hook_errors_interactive_tests
            COMMAND
                "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/core/test_hook_errors_interactive.py"
                $<TARGET_FILE:cjsh>
        )
        cjsh_add_test(
            NAME job_notification_interactive_tests
            COMMAND
                "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/core/test_job_notifications_interactive.py"
                $<TARGET_FILE:cjsh>
        )
        cjsh_add_test(
            NAME prompt_redraw_interactive_tests
            COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/core/test_prompt_redraw_interactive.py"
                    $<TARGET_FILE:cjsh>
        )
        cjsh_add_test(
            NAME prompt_security_interactive_tests
            COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/core/test_prompt_security_interactive.py"
                    $<TARGET_FILE:cjsh>
        )
    endif()

    if(UNIX)
        cjsh_add_test(
            NAME generate_completions_integration_tests
            COMMAND
                "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/core/test_generate_completions.py"
                $<TARGET_FILE:cjsh>
        )
    endif()

    if(APPLE AND TARGET syscall_fault_injector)
        cjsh_add_test(
            NAME syscall_fault_tests
            COMMAND
                "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/core/test_syscall_faults.py"
                $<TARGET_FILE:cjsh> $<TARGET_FILE:syscall_fault_injector>
        )
    endif()

    if(TARGET fg_terminal_race_injector)
        cjsh_add_test(
            NAME process_group_launch_tests
            COMMAND
                "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/core/test_process_group_launch.py"
                $<TARGET_FILE:cjsh> $<TARGET_FILE:fg_terminal_race_injector>
        )
        cjsh_add_test(
            NAME function_pipeline_job_control_tests
            COMMAND
                "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/core/test_function_pipeline_job_control.py"
                $<TARGET_FILE:cjsh> $<TARGET_FILE:fg_terminal_race_injector>
        )
        set_tests_properties(function_pipeline_job_control_tests PROPERTIES
            ENVIRONMENT "TERM=xterm-256color"
        )
    endif()

    cjsh_add_test(
        NAME test_runner_terminal_safety
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/runner/test_terminal_safety.py"
                $<TARGET_FILE:cjsh_test_runner> $<TARGET_FILE:function_syntax_tests> $<TARGET_FILE:cjsh>
    )
    cjsh_add_test(
        NAME ctest_summary_tests
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/runner/test_ctest_summary.py"
    )
    cjsh_add_test(
        NAME terminal_recovery_tests
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_terminal_recovery.py"
                $<TARGET_FILE:cjsh>
    )
    cjsh_add_test(
        NAME substitution_terminal_tests
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/core/test_substitution_terminal.py"
                $<TARGET_FILE:cjsh>
    )
    # Without CTestCostData.txt (as on CI), CTest runs tests in declaration order.
    # COST starts the slowest suites first so they do not run alone at the end.
    # Values are approximate CI seconds. Local cost data takes priority.
    foreach(_slow_test IN ITEMS
            build_system_configuration_tests:380
            shell.test_shift_positional:125
            posix.core:100
            isocline_allocation_tests:95
            shell.test_tree_execution:80
            scoped_dialect.core:72
            completion_tests:70
            zsh.widgets:68
            posix.builtins:63
            agent_mode_interactive_tests:60
            completion_round_trip_tests:55
            posix.expansion:50
            bash.recorded:48
            shell.test_brace_expansion:47
            syntax_regression_tests:46
            isocline_input_scrollbar_tests:45
            time_test_dialect_tests:43
            completion_latency_tests:42
            execution_jobs_signals_tests:41
            terminal_recovery_tests:40
            shell.test_script_control_flow:30
            shell.test_expansion_performance:25
            shell.test_mapfile_performance:25
            syntax_parser_tests:20)
        string(REPLACE ":" ";" _slow_test "${_slow_test}")
        list(GET _slow_test 0 _slow_name)
        list(GET _slow_test 1 _slow_cost)
        if(TEST "${_slow_name}")
            set_tests_properties("${_slow_name}" PROPERTIES COST ${_slow_cost})
        endif()
    endforeach()

    if(UNIX)
        add_subdirectory(conformance)
    endif()
elseif(UNIX AND CJSH_REQUIRE_CONFORMANCE)
    cjsh_add_test(NAME conformance.python COMMAND sh -c
        "echo 'Install Python 3 and configure the release build again.' >&2 && exit 1")
    set_tests_properties(conformance.python PROPERTIES LABELS "conformance;conformance-slow;corpus")
endif()
