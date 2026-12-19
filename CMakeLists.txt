cmake_minimum_required(VERSION 3.16)

# For a CMake project that does not use libnima. In your CMakeLists.txt:
#
#   add_subdirectory(osal)
#   add_subdirectory(ask)
#   target_link_libraries(${CMAKE_PROJECT_NAME} nimaltd::ask)
#
# INTERFACE on purpose, the same kind of target libnima writes: ask.c is
# compiled as part of your own target, so it finds main.h and the HAL with your
# include paths and defines. The host tests are a project of their own, in test/.

add_library(ask_lib INTERFACE)
add_library(nimaltd::ask ALIAS ask_lib)

target_sources(ask_lib INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src/ask.c)
target_include_directories(ask_lib INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_features(ask_lib INTERFACE c_std_11)

# ask_tx_send() waits through osal. Add it to the build as well, with
# add_subdirectory(osal), before or after this one.
target_link_libraries(ask_lib INTERFACE nimaltd::osal)
