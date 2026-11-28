cmake_minimum_required(VERSION 3.16)
project(editcore VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(EDITCORE_BUILD_TESTS "Build editcore unit and fuzz tests" ON)
option(EDITCORE_BUILD_BENCH "Build editcore benchmarks" OFF)

file(GLOB EDITCORE_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.c")

if(EDITCORE_SOURCES)
    add_library(editcore STATIC ${EDITCORE_SOURCES})
    target_include_directories(editcore
        PUBLIC
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
            $<INSTALL_INTERFACE:include>
        PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src
    )
    if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(editcore PRIVATE
            -pedantic -Wall -Wextra -Werror -Wshadow -Wconversion
            -Wstrict-prototypes -Wmissing-prototypes
        )
    endif()
    set_target_properties(editcore PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()

if(EDITCORE_BUILD_TESTS AND TARGET editcore)
    enable_testing()
    file(GLOB EDITCORE_TESTS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_*.c")
    file(GLOB EDITCORE_TEST_HELPERS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/helper_*.c")
    foreach(test_src ${EDITCORE_TESTS})
        get_filename_component(test_name ${test_src} NAME_WE)
        add_executable(${test_name} ${test_src} ${EDITCORE_TEST_HELPERS})
        target_link_libraries(${test_name} PRIVATE editcore)
        target_include_directories(${test_name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
        add_test(NAME ${test_name} COMMAND ${test_name})
    endforeach()
endif()

if(EDITCORE_BUILD_BENCH AND TARGET editcore)
    file(GLOB EDITCORE_BENCHES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/bench/bench_*.c")
    foreach(bench_src ${EDITCORE_BENCHES})
        get_filename_component(bench_name ${bench_src} NAME_WE)
        add_executable(${bench_name} ${bench_src})
        target_link_libraries(${bench_name} PRIVATE editcore)
    endforeach()
endif()
