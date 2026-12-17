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
