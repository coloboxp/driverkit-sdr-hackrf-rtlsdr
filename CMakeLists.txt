cmake_minimum_required(VERSION 3.20)
project(libhackrf_driverkit C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

add_library(hackrf_driverkit STATIC
  src/protocol_helpers.c
  src/ring_buffer.c
  src/hackrf_driver.c
  src/hackrf_compat.c
)

target_include_directories(hackrf_driverkit
  PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

add_library(rtlsdr_driverkit STATIC
  src/rtlsdr_protocol_helpers.c
  src/rtlsdr_ring_buffer.c
  src/rtlsdr_driver.c
  src/rtlsdr_compat.c
)

target_include_directories(rtlsdr_driverkit
  PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

enable_testing()

add_executable(test_protocol_helpers tests/test_protocol_helpers.c)
target_link_libraries(test_protocol_helpers PRIVATE hackrf_driverkit)
add_test(NAME protocol_helpers COMMAND test_protocol_helpers)

add_executable(test_ring_buffer tests/test_ring_buffer.c)
target_link_libraries(test_ring_buffer PRIVATE hackrf_driverkit)
add_test(NAME ring_buffer COMMAND test_ring_buffer)

add_executable(test_hackrf_driver tests/test_hackrf_driver.c)
target_link_libraries(test_hackrf_driver PRIVATE hackrf_driverkit)
add_test(NAME hackrf_driver COMMAND test_hackrf_driver)

add_executable(test_hackrf_compat tests/test_hackrf_compat.c)
target_link_libraries(test_hackrf_compat PRIVATE hackrf_driverkit)
add_test(NAME hackrf_compat COMMAND test_hackrf_compat)

add_executable(test_rtlsdr_protocol_helpers tests/test_rtlsdr_protocol_helpers.c)
target_link_libraries(test_rtlsdr_protocol_helpers PRIVATE rtlsdr_driverkit)
add_test(NAME rtlsdr_protocol_helpers COMMAND test_rtlsdr_protocol_helpers)

add_executable(test_rtlsdr_ring_buffer tests/test_rtlsdr_ring_buffer.c)
target_link_libraries(test_rtlsdr_ring_buffer PRIVATE rtlsdr_driverkit)
add_test(NAME rtlsdr_ring_buffer COMMAND test_rtlsdr_ring_buffer)

add_executable(test_rtlsdr_driver tests/test_rtlsdr_driver.c)
target_link_libraries(test_rtlsdr_driver PRIVATE rtlsdr_driverkit)
add_test(NAME rtlsdr_driver COMMAND test_rtlsdr_driver)

add_executable(test_rtlsdr_compat tests/test_rtlsdr_compat.c)
target_link_libraries(test_rtlsdr_compat PRIVATE rtlsdr_driverkit)
add_test(NAME rtlsdr_compat COMMAND test_rtlsdr_compat)
