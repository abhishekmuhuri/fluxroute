cmake_minimum_required(VERSION 3.20)
project(fluxroute LANGUAGES CXX)

find_package(Threads REQUIRED)
add_library(router src/routes.cpp src/router.cpp)
target_include_directories(router PUBLIC src)
target_compile_features(router PUBLIC cxx_std_20)
target_link_libraries(router PUBLIC Threads::Threads)

add_executable(fluxroute src/main.cpp)
target_link_libraries(fluxroute PRIVATE router)
add_executable(benchmark tests/benchmark.cpp)
target_link_libraries(benchmark PRIVATE router)

include(CTest)
if(BUILD_TESTING)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_executable(router_tests tests/router_tests.cpp)
    target_link_libraries(router_tests PRIVATE router)
    add_test(NAME forwarding COMMAND router_tests)
    add_test(NAME two_ports COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/two_ports.py $<TARGET_FILE:fluxroute>)
    set_tests_properties(forwarding two_ports PROPERTIES TIMEOUT 20)
endif()
