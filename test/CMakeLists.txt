# The host tests, a CMake project of their own: python test/run_tests.py builds
# and runs them. The CMakeLists.txt at the top of the repository is the one for
# your application, and has nothing of the tests.
cmake_minimum_required(VERSION 3.16)
project(ask_tests LANGUAGES C)
enable_testing()

# Unity is vendored in test/unity. It is third party code, so it is built as its
# own target and is deliberately left out of this project's -Werror.
add_library(unity STATIC unity/unity.c)
target_include_directories(unity PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/unity)

# One build of the library and its tests, with the settings given. The stub
# main.h stands in for your project's, and the osal in fake/ for the real one.
# ask reaches the RTOS only through osal_pause(), which the test file makes a
# sleep to the next tick, as with an RTOS, or nothing, as bare metal, so there is
# no build per RTOS: those are osal's tests to run.
function(ask_suite name)
    add_library(${name} STATIC ${CMAKE_CURRENT_SOURCE_DIR}/../src/ask.c)
    target_include_directories(${name} PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/../src
        ${CMAKE_CURRENT_SOURCE_DIR}/stub
        ${CMAKE_CURRENT_SOURCE_DIR}/fake)
    target_compile_definitions(${name} PUBLIC ${ARGN})
    target_compile_features(${name} PUBLIC c_std_11)

    # The test file has a radio, two timers and a DMA of its own.
    add_executable(test_${name} test_ask.c)
    target_link_libraries(test_${name} PRIVATE ${name} unity)

    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        set(warnings -Wall -Wextra -Wpedantic -Werror -Wundef -Wformat -Wformat-security)
        target_compile_options(${name} PRIVATE ${warnings})
        target_compile_options(test_${name} PRIVATE ${warnings})
    endif()

    add_test(NAME ${name} COMMAND test_${name})
endfunction()

# The two kinds of DMA the HAL has: one that counts pulses and goes round by
# itself, and the GPDMA of the H5, U5 and H7RS, a linked list that counts bytes.
ask_suite(ask)
ask_suite(ask_gpdma STUB_GPDMA)

# Other settings. ASK_CONFIG_H is the guard of ask_config.h, so that file is skipped
# and what is not named here is the header's default.
ask_suite(ask_defaults ASK_CONFIG_H)
ask_suite(ask_no_long ASK_CONFIG_H ASK_LONG_MS=0U)
ask_suite(ask_no_repeat ASK_CONFIG_H ASK_REPEAT_MS=0U)
ask_suite(ask_no_ht12e ASK_CONFIG_H ASK_USE_HT12E=0U)
ask_suite(ask_hcs301 ASK_CONFIG_H ASK_USE_HCS301=1U)
ask_suite(ask_hcs301_gpdma STUB_GPDMA ASK_CONFIG_H ASK_USE_HCS301=1U ASK_USE_HT12E=0U)
ask_suite(ask_somfy ASK_CONFIG_H ASK_USE_SOMFY=1U ASK_USE_HT12E=0U)
ask_suite(ask_all_gpdma STUB_GPDMA ASK_CONFIG_H ASK_USE_SOMFY=1U ASK_USE_HCS301=1U)
