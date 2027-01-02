# The SMS base, driven through the host ports and checked on the rendered line.
set(PROGRAM sms_test)

add_executable(${PROGRAM} sms_test.c)
target_link_libraries(${PROGRAM} PRIVATE pico9918_core)

target_include_directories(${PROGRAM} PRIVATE
  ${CMAKE_SOURCE_DIR}/src
  ${CMAKE_BINARY_DIR}/src)
