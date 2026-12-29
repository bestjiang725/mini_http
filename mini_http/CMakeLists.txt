cmake_minimum_required(VERSION 3.20)
project(mini_http CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug)
endif()

add_compile_options(-Wall -Wextra -Wpedantic -Wshadow -Wconversion)

add_executable(mini_http
    src/main.cpp
    src/http.cpp
    src/thread_pool.cpp
)

target_include_directories(mini_http PRIVATE include)

find_package(Threads REQUIRED)
target_link_libraries(mini_http PRIVATE Threads::Threads)

include(CTest)

if(BUILD_TESTING)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)

    add_test(
        NAME integration
        COMMAND Python3::Interpreter
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/integration.py
                $<TARGET_FILE:mini_http>
    )
    set_tests_properties(integration PROPERTIES TIMEOUT 30)
endif()