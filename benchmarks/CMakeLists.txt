find_package(Threads REQUIRED)

# Benchmark Sources
set(BENCHMARK_SOURCES
    spsc_queue_benchmark.cpp
)

add_executable(dsa_benchmarks ${BENCHMARK_SOURCES})

target_include_directories(dsa_benchmarks
    PRIVATE
        ${PROJECT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}
)
target_link_libraries(dsa_benchmarks
    PRIVATE
        dsa_lib
        Threads::Threads
)
