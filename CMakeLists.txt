cmake_minimum_required(VERSION 3.20)

project(uber_engine LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ── cpp-httplib (single-header, fetched at configure time) ──────────────────
include(FetchContent)
FetchContent_Declare(
    httplib
    GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
    GIT_TAG        v0.16.3
)
# EXCLUDE_FROM_ALL: don't build httplib's own examples/tests
set(HTTPLIB_COMPILE OFF CACHE BOOL "" FORCE)   # keep header-only mode
FetchContent_MakeAvailable(httplib)

# ── Common sources shared by all targets ────────────────────────────────────
set(UBER_SOURCES
    core/models/Location.cpp
    core/models/Payment.cpp
    core/models/Rider.cpp
    core/models/Driver.cpp
    core/models/Ride.cpp
    core/services/RiderService.cpp
    core/services/DriverService.cpp
    core/services/DispatchSystem.cpp
    concurrency/ThreadPool.cpp
    concurrency/RideLock.cpp
    engine/pricing/BasePricingStrategy.cpp
    engine/pricing/SurgePricingStrategy.cpp
    engine/pricing/FlatRatePricingStrategy.cpp
    engine/pricing/PerKmPricingStrategy.cpp
    engine/pricing/PricingEngine.cpp
    engine/matching/SpatialGrid.cpp
    engine/matching/DriverSelector.cpp
    engine/matching/MatchingEngine.cpp
    engine/state/RideStateMachine.cpp
    simulation/MetricsCollector.cpp
    simulation/RideSimulator.cpp
)

# ── Compiler warning flags ───────────────────────────────────────────────────
if(MSVC)
    set(UBER_WARN_FLAGS /W4 /permissive-)
    set(UBER_SERVER_DEFS _WIN32_WINNT=0x0601 _CRT_SECURE_NO_WARNINGS)
else()
    set(UBER_WARN_FLAGS -Wall -Wextra -Wpedantic)
endif()

# ── 1. Original simulation binary (unchanged) ────────────────────────────────
add_executable(uber_engine main.cpp ${UBER_SOURCES})
target_include_directories(uber_engine PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(uber_engine PRIVATE ${UBER_WARN_FLAGS})

# ── 2. HTTP server binary ────────────────────────────────────────────────────
#
# Uses cpp-httplib (header-only) for the network layer.
# httplib.h must be copied into the http/ directory — see BENCHMARK.md.
add_executable(uber_server
    server_main.cpp
    http/UberHttpServer.cpp
    ${UBER_SOURCES}
)
target_include_directories(uber_server PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${httplib_SOURCE_DIR}  # exposes httplib.h from the fetched repo
)
target_compile_options(uber_server PRIVATE ${UBER_WARN_FLAGS})

if(MSVC)
    target_compile_definitions(uber_server PRIVATE ${UBER_SERVER_DEFS})
    target_link_libraries(uber_server PRIVATE ws2_32)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(uber_server PRIVATE Threads::Threads)
endif()

# ── 3. Unit tests (optional) ─────────────────────────────────────────────────
option(BUILD_TESTS "Build unit tests" OFF)

if(BUILD_TESTS)
    find_package(GTest REQUIRED)
    add_executable(uber_tests tests/test_uber.cpp
        concurrency/RideLock.cpp
        concurrency/ThreadPool.cpp
        core/models/Driver.cpp
        core/models/Location.cpp
        core/models/Ride.cpp
        core/models/Rider.cpp
        engine/matching/SpatialGrid.cpp
        engine/pricing/BasePricingStrategy.cpp
        engine/pricing/FlatRatePricingStrategy.cpp
        engine/pricing/PerKmPricingStrategy.cpp
        engine/pricing/SurgePricingStrategy.cpp
        engine/state/RideStateMachine.cpp
    )
    target_include_directories(uber_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(uber_tests GTest::gtest GTest::gtest_main)
    add_test(NAME UberTests COMMAND uber_tests)
endif()
