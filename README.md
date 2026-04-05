# Uber Ride-Hailing — Low Level Design (C++)

A production-style LLD simulation of a ride-hailing backend — custom spatial index,
bounded thread pool, per-ride locking, and runtime-swappable pricing strategies.

---

## Architecture

```
┌─────────────────────────────────────────────────────────────┐
│  Interfaces (SOLID)                                         │
│  IPricingStrategy · IMatchingEngine · IObserver             │
│  IDriverSelector                                            │
└────────────┬────────────────┬──────────────────────────────┘
             │                │
  ┌──────────▼────────┐  ┌───▼──────────────┐  ┌────────────────┐
  │  Pricing Engine   │  │  Matching Engine  │  │  Ride FSM      │
  │  Strategy Pattern │  │  SpatialGrid O(k) │  │  Guarded       │
  │  PerKm/Flat/Surge │  │  Ring expansion   │  │  transitions   │
  └──────────┬────────┘  └───┬──────────────┘  └───────┬────────┘
             │               │                          │
  ┌──────────▼───────────────▼──────────────────────────▼────────┐
  │                      DispatchSystem                           │
  │  Phase 1: demand metrics (dispatchMutex_)                     │
  │  Phase 2: matching      (MatchingEngine's own lock)           │
  │  Phase 3: state change  (per-ride RideLock)                   │
  │  Phase 4: bookkeeping   (dispatchMutex_)                      │
  └────────────────────────────┬──────────────────────────────────┘
                               │
  ┌────────────────────────────▼──────────────────────────────────┐
  │  Concurrency                                                  │
  │  ThreadPool (8 workers · bounded queue · backpressure)        │
  │  RideMutexRegistry (per-ride fine-grained mutex)              │
  │  MetricsCollector  (singleton · P50/P95/P99 latency)          │
  └───────────────────────────────────────────────────────────────┘
```

---

## Design Decisions

| Problem | Solution | Why |
|---|---|---|
| Nearest driver lookup | `SpatialGrid` with ring expansion | O(k) vs O(n) full scan |
| Concurrent ride updates | Per-ride `RideMutexRegistry` | No global lock bottleneck |
| Pricing flexibility | Strategy Pattern (runtime swap) | Open/Closed Principle |
| Surge detection | demand/supply ratio > 0.7 | Fleet-size independent |
| Ride lifecycle | `RideStateMachine` (FSM) | Invalid transitions throw |
| Worker overload | `ThreadPool` bounded queue | Backpressure, no task loss |
| Memory growth | `pruneCompletedRides` (TTL) | Evicts old rides + mutexes |
| Metrics | Lazy-sorted P50/P95/P99 | No sort on every insert |

---

## Key Design Patterns

- **Strategy** — `IPricingStrategy` → `PerKmPricingStrategy`, `FlatRatePricingStrategy`, `SurgePricingStrategy`
- **Observer** — `IObserver` → `DispatchSystem` observes driver location changes
- **State Machine** — `RideStateMachine` enforces `REQUESTED → ASSIGNED → IN_PROGRESS → COMPLETED`
- **Singleton** — `MetricsCollector` (thread-safe)
- **Service Layer** — `DriverService`, `RiderService` decouple domain logic from orchestration

---

## Building

### Prerequisites
- CMake ≥ 3.20
- C++17 compiler (MSVC 19 / GCC 11 / Clang 13+)
- (Optional) Google Test — for `BUILD_TESTS=ON`

### Build (simulation only)
```bash
cmake -S . -B build
cmake --build build
./build/uber_engine
```

### Build with tests
```bash
cmake -S . -B build -DBUILD_TESTS=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

### CMakeLists.txt snippet for tests
```cmake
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
    target_link_libraries(uber_tests GTest::gtest GTest::gtest_main)
    add_test(NAME UberTests COMMAND uber_tests)
endif()
```

---

## Simulation Output

```
Starting simulation: 500 rides, 50 drivers, 8 worker threads

=== Simulation Report ===
Rides completed   : 487
Rides cancelled   : 13
Surge rides       : 142 (29.2%)
Avg fare          : ₹ 312.40
P50 wait time     : 180 ms
P95 wait time     : 420 ms
P99 wait time     : 680 ms
Driver utilization: 78.4%
Wall time         : 2.3 s
```

---

## What I Learned

- How to implement a custom spatial index (uniform grid + ring expansion) to reduce nearest-neighbour search from O(n) to O(k)
- Lock decomposition — splitting a coarse critical section into per-phase locks so the expensive matching step doesn't block other threads
- Why per-resource mutexes (RideMutexRegistry) beat a single global lock for concurrent ride state updates
- How P-percentile latency metrics work and why average alone is misleading
- Designing a bounded thread pool with backpressure to prevent runaway queue growth under load
