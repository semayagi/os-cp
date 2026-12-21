cmake_minimum_required(VERSION 3.16)
project(os_cp_bulls_cows LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_compile_options(-Wall -Wextra -Wpedantic)

find_path(ZMQ_INCLUDE_DIR zmq.h)
find_library(ZMQ_LIBRARY zmq)
if(NOT ZMQ_INCLUDE_DIR OR NOT ZMQ_LIBRARY)
    message(FATAL_ERROR "ZeroMQ не найден. Установите пакет libzmq3-dev")
endif()

add_executable(server src/server.cpp)
target_include_directories(server PRIVATE src ${ZMQ_INCLUDE_DIR})
target_link_libraries(server PRIVATE ${ZMQ_LIBRARY})

add_executable(client src/client.cpp)
target_include_directories(client PRIVATE src ${ZMQ_INCLUDE_DIR})
target_link_libraries(client PRIVATE ${ZMQ_LIBRARY})
