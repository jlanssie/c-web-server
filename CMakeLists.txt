cmake_minimum_required(VERSION 3.16)
project(c_web_server LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

if(WIN32)
  set(SERVER_LIBRARIES ws2_32)
else()
  find_package(Threads REQUIRED)
  set(SERVER_LIBRARIES Threads::Threads)
endif()

add_executable(c-web-server src/main.c)
target_link_libraries(c-web-server PRIVATE ${SERVER_LIBRARIES})

include(CTest)
if(BUILD_TESTING)
  find_package(Python3 COMPONENTS Interpreter)
  if(Python3_Interpreter_FOUND)
    # Use an ephemeral port for the test build so another local server is unaffected.
    add_executable(c-web-server-test src/main.c)
    target_compile_definitions(c-web-server-test PRIVATE SERVER_PORT=0)
    target_link_libraries(c-web-server-test PRIVATE ${SERVER_LIBRARIES})
    add_test(NAME server_tests
      COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_server.py" "$<TARGET_FILE:c-web-server-test>")
  else()
    message(WARNING "Python 3 not found; server integration tests are unavailable")
  endif()
endif()
