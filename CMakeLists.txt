cmake_minimum_required(VERSION 3.16)
project(os_cp_bulls_cows LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_compile_options(-Wall -Wextra -Wpedantic)

find_package(Threads REQUIRED)
find_path(ZMQ_INCLUDE_DIR zmq.h)
find_library(ZMQ_LIBRARY zmq)

if(NOT ZMQ_INCLUDE_DIR OR NOT ZMQ_LIBRARY)
    message(STATUS "Системный libzmq3-dev не найден — собираем официальный libzmq 4.3.5 (static) на этапе конфигурации...")
    set(ZMQ_VER "4.3.5")
    set(ZMQ_BASE_DIR "${CMAKE_BINARY_DIR}/_zmq_vendor")
    set(ZMQ_TARBALL "${ZMQ_BASE_DIR}/zeromq-${ZMQ_VER}.tar.gz")
    set(ZMQ_SRC_DIR "${ZMQ_BASE_DIR}/zeromq-${ZMQ_VER}")
    set(ZMQ_BUILD_DIR "${ZMQ_BASE_DIR}/build")
    set(ZMQ_INSTALL_DIR "${ZMQ_BASE_DIR}/install")

    if(NOT EXISTS "${ZMQ_INSTALL_DIR}/include/zmq.h")
        file(MAKE_DIRECTORY "${ZMQ_BASE_DIR}")
        if(NOT EXISTS "${ZMQ_TARBALL}")
            file(DOWNLOAD
                "https://github.com/zeromq/libzmq/releases/download/v${ZMQ_VER}/zeromq-${ZMQ_VER}.tar.gz"
                "${ZMQ_TARBALL}"
                SHOW_PROGRESS
                TLS_VERIFY ON
                STATUS ZMQ_DL_STATUS
            )
            list(GET ZMQ_DL_STATUS 0 ZMQ_DL_CODE)
            if(NOT ZMQ_DL_CODE EQUAL 0)
                message(FATAL_ERROR "Не удалось скачать libzmq ${ZMQ_VER}: ${ZMQ_DL_STATUS}. Установите пакет libzmq3-dev.")
            endif()
        endif()

        file(ARCHIVE_EXTRACT INPUT "${ZMQ_TARBALL}" DESTINATION "${ZMQ_BASE_DIR}")

        include(ProcessorCount)
        ProcessorCount(ZMQ_NPROC)
        if(NOT ZMQ_NPROC OR ZMQ_NPROC LESS 1)
            set(ZMQ_NPROC 2)
        endif()

        execute_process(
            COMMAND "${CMAKE_COMMAND}"
                -S "${ZMQ_SRC_DIR}"
                -B "${ZMQ_BUILD_DIR}"
                -DCMAKE_BUILD_TYPE=Release
                -DCMAKE_INSTALL_PREFIX=${ZMQ_INSTALL_DIR}
                -DBUILD_SHARED=OFF
                -DBUILD_STATIC=ON
                -DBUILD_TESTS=OFF
                -DWITH_PERF_TOOL=OFF
                -DENABLE_DRAFTS=OFF
                -DENABLE_CURVE=OFF
                -DWITH_TLS=OFF
                -DWITH_DOCS=OFF
                -DENABLE_CPACK=OFF
            RESULT_VARIABLE ZMQ_CFG_RES
        )
        if(NOT ZMQ_CFG_RES EQUAL 0)
            message(FATAL_ERROR "Ошибка конфигурации libzmq (код ${ZMQ_CFG_RES})")
        endif()

        execute_process(
            COMMAND "${CMAKE_COMMAND}" --build "${ZMQ_BUILD_DIR}" --target libzmq-static --parallel "${ZMQ_NPROC}"
            RESULT_VARIABLE ZMQ_BLD_RES
        )
        if(NOT ZMQ_BLD_RES EQUAL 0)
            message(FATAL_ERROR "Ошибка сборки libzmq (код ${ZMQ_BLD_RES})")
        endif()

        execute_process(
            COMMAND "${CMAKE_COMMAND}" --install "${ZMQ_BUILD_DIR}"
            RESULT_VARIABLE ZMQ_INST_RES
        )
        if(NOT ZMQ_INST_RES EQUAL 0)
            message(FATAL_ERROR "Ошибка установки libzmq (код ${ZMQ_INST_RES})")
        endif()
    endif()

    unset(ZMQ_INCLUDE_DIR CACHE)
    unset(ZMQ_LIBRARY CACHE)
    find_path(ZMQ_INCLUDE_DIR zmq.h PATHS "${ZMQ_INSTALL_DIR}/include" NO_DEFAULT_PATH)
    find_library(ZMQ_LIBRARY NAMES zmq libzmq.a PATHS "${ZMQ_INSTALL_DIR}/lib" "${ZMQ_INSTALL_DIR}/lib64" NO_DEFAULT_PATH)
    if(NOT ZMQ_INCLUDE_DIR OR NOT ZMQ_LIBRARY)
        message(FATAL_ERROR "ZeroMQ не найден после сборки. Установите пакет libzmq3-dev")
    endif()
    set(ZMQ_EXTRA_LIBS Threads::Threads)
endif()

add_executable(server src/server.cpp)
target_include_directories(server PRIVATE src ${ZMQ_INCLUDE_DIR})
target_link_libraries(server PRIVATE ${ZMQ_LIBRARY} ${ZMQ_EXTRA_LIBS})

add_executable(client src/client.cpp)
target_include_directories(client PRIVATE src ${ZMQ_INCLUDE_DIR})
target_link_libraries(client PRIVATE ${ZMQ_LIBRARY} ${ZMQ_EXTRA_LIBS})
