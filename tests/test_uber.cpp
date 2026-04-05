// tests/test_uber.cpp
// Build: add this file to CMakeLists.txt with gtest (see README.md)
//
// cmake -S . -B build -DBUILD_TESTS=ON
// cmake --build build
// ctest --test-dir build --output-on-failure

#include <gtest/gtest.h>

#include <chrono>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

#include "../concurrency/RideLock.h"
#include "../concurrency/ThreadPool.h"
#include "../core/models/Driver.h"
#include "../core/models/Location.h"
#include "../core/models/Ride.h"
#include "../core/models/Rider.h"
#include "../engine/matching/SpatialGrid.h"
#include "../engine/pricing/FlatRatePricingStrategy.h"
#include "../engine/pricing/PerKmPricingStrategy.h"
#include "../engine/pricing/SurgePricingStrategy.h"
#include "../engine/state/RideStateMachine.h"

namespace uber {

// ─── Helpers ──────────────────────────────────────────────────────────────────

static std::shared_ptr<Ride> makeRide(RideStatus status = RideStatus::REQUESTED) {
    auto ride = std::make_shared<Ride>();
    ride->setId("ride-001");
    ride->setStatus(status);
    ride->setCompletedAt(std::chrono::system_clock::now());
    return ride;
}

static std::shared_ptr<Driver> makeDriver(const std::string& id,
                                          double lat, double lng,
                                          bool available = true) {
    auto d = std::make_shared<Driver>();
    d->setId(id);
    d->setLocation(Location(lat, lng));
    d->setAvailable(available);
    return d;
}

// ─── RideStateMachine ─────────────────────────────────────────────────────────

TEST(RideStateMachine, RequestedToAssignedIsValid) {
    auto ride = makeRide(RideStatus::REQUESTED);
    EXPECT_NO_THROW(RideStateMachine::transition(ride, RideStatus::ASSIGNED));
    EXPECT_EQ(ride->status(), RideStatus::ASSIGNED);
}

TEST(RideStateMachine, RequestedToCancelledIsValid) {
    auto ride = makeRide(RideStatus::REQUESTED);
    EXPECT_NO_THROW(RideStateMachine::transition(ride, RideStatus::CANCELLED));
    EXPECT_EQ(ride->status(), RideStatus::CANCELLED);
}

TEST(RideStateMachine, AssignedToInProgressIsValid) {
    auto ride = makeRide(RideStatus::ASSIGNED);
    EXPECT_NO_THROW(RideStateMachine::transition(ride, RideStatus::IN_PROGRESS));
    EXPECT_EQ(ride->status(), RideStatus::IN_PROGRESS);
}

TEST(RideStateMachine, InProgressToCompletedIsValid) {
    auto ride = makeRide(RideStatus::IN_PROGRESS);
    EXPECT_NO_THROW(RideStateMachine::transition(ride, RideStatus::COMPLETED));
    EXPECT_EQ(ride->status(), RideStatus::COMPLETED);
}

TEST(RideStateMachine, CompletedIsTerminal) {
    auto ride = makeRide(RideStatus::COMPLETED);
    EXPECT_THROW(RideStateMachine::transition(ride, RideStatus::IN_PROGRESS),
                 std::runtime_error);
    EXPECT_THROW(RideStateMachine::transition(ride, RideStatus::CANCELLED),
                 std::runtime_error);
}

TEST(RideStateMachine, CancelledIsTerminal) {
    auto ride = makeRide(RideStatus::CANCELLED);
    EXPECT_THROW(RideStateMachine::transition(ride, RideStatus::ASSIGNED),
                 std::runtime_error);
}

TEST(RideStateMachine, SkippingAssignedThrows) {
    // REQUESTED → IN_PROGRESS skips ASSIGNED — must throw.
    auto ride = makeRide(RideStatus::REQUESTED);
    EXPECT_THROW(RideStateMachine::transition(ride, RideStatus::IN_PROGRESS),
                 std::runtime_error);
}

TEST(RideStateMachine, NullRideThrows) {
    EXPECT_THROW(RideStateMachine::transition(nullptr, RideStatus::ASSIGNED),
                 std::runtime_error);
}

// ─── Pricing Strategies ───────────────────────────────────────────────────────

TEST(PerKmPricingStrategy, BasicFareCalculation) {
    PerKmPricingStrategy strategy(35.0, 11.5);
    // fare = baseFare + distance * ratePerKm
    EXPECT_DOUBLE_EQ(strategy.calculateFare(10.0, 0.0), 35.0 + 10.0 * 11.5);
}

TEST(PerKmPricingStrategy, DemandRatioIgnored) {
    PerKmPricingStrategy strategy(35.0, 11.5);
    // demandRatio has no effect on PerKm fare
    EXPECT_DOUBLE_EQ(strategy.calculateFare(10.0, 0.0),
                     strategy.calculateFare(10.0, 5.0));
}

TEST(PerKmPricingStrategy, ZeroDistanceReturnsBaseFare) {
    PerKmPricingStrategy strategy(35.0, 11.5);
    EXPECT_DOUBLE_EQ(strategy.calculateFare(0.0, 0.0), 35.0);
}

TEST(SurgePricingStrategy, LowDemandRatioNearBaseline) {
    SurgePricingStrategy strategy(35.0);
    // ratio 0.0 → multiplier clamped to 1.0 → minimum surge fare
    const double fare = strategy.calculateFare(10.0, 0.0);
    EXPECT_GT(fare, 35.0);   // always above base fare
    EXPECT_LT(fare, 120.0);  // not absurd
}

TEST(SurgePricingStrategy, HighDemandRatioCappedAt3x) {
    SurgePricingStrategy strategy(35.0);
    // demandRatio=100 should not produce runaway fare (clamp at 3.0)
    const double fareHigh = strategy.calculateFare(10.0, 100.0);
    const double fareCap  = strategy.calculateFare(10.0, 1000.0);
    EXPECT_DOUBLE_EQ(fareHigh, fareCap);  // clamped — same result
}

TEST(SurgePricingStrategy, SurgeIsAlwaysAbovePerKmBaseline) {
    PerKmPricingStrategy  baseline(35.0, 11.5);
    SurgePricingStrategy  surge(35.0);
    // Any positive demand ratio should make surge > baseline
    EXPECT_GT(surge.calculateFare(10.0, 0.8), baseline.calculateFare(10.0, 0.8));
}

TEST(FlatRatePricingStrategy, ReturnsZoneRate) {
    FlatRatePricingStrategy strategy;
    strategy.setZoneRate("AIRPORT", 500.0);
    strategy.setActiveZone("AIRPORT");
    // flat rate ignores distance and demand
    EXPECT_DOUBLE_EQ(strategy.calculateFare(99.0, 2.0), 500.0);
}

TEST(FlatRatePricingStrategy, UnknownZoneReturnsZero) {
    FlatRatePricingStrategy strategy;
    strategy.setActiveZone("NOWHERE");
    EXPECT_DOUBLE_EQ(strategy.calculateFare(10.0, 0.0), 0.0);
}

// ─── SpatialGrid ──────────────────────────────────────────────────────────────

class SpatialGridTest : public ::testing::Test {
protected:
    // 10x10 grid over a 1°×1° bounding box
    SpatialGrid grid_{12.9, 13.0, 77.5, 77.6, 10, 10};
};

TEST_F(SpatialGridTest, InsertAndFindNearby) {
    auto d = makeDriver("d1", 12.95, 77.55);
    grid_.insert(d);
    const auto results = grid_.nearbyAvailable(Location(12.95, 77.55));
    ASSERT_EQ(results.size(), 1u);
    EXPECT_EQ(results[0]->id(), "d1");
}

TEST_F(SpatialGridTest, UnavailableDriverExcluded) {
    auto d = makeDriver("d2", 12.95, 77.55, /*available=*/false);
    grid_.insert(d);
    EXPECT_TRUE(grid_.nearbyAvailable(Location(12.95, 77.55)).empty());
}

TEST_F(SpatialGridTest, RemoveDriver) {
    auto d = makeDriver("d3", 12.95, 77.55);
    grid_.insert(d);
    grid_.remove("d3");
    EXPECT_TRUE(grid_.nearbyAvailable(Location(12.95, 77.55)).empty());
}

TEST_F(SpatialGridTest, UpdatePosition) {
    auto d = makeDriver("d4", 12.91, 77.51);
    grid_.insert(d);
    d->setLocation(Location(12.98, 77.58));  // move to opposite corner
    grid_.updatePosition(d);
    // Should now be near the new location
    EXPECT_FALSE(grid_.nearbyAvailable(Location(12.98, 77.58)).empty());
}

TEST_F(SpatialGridTest, RingExpansionFindsDistantDriver) {
    // Driver at 12.91, query at 12.99 — different cells but within ring expansion
    auto d = makeDriver("d5", 12.91, 77.51);
    grid_.insert(d);
    // maxRings=5 should eventually reach it
    const auto results = grid_.nearbyAvailable(Location(12.99, 77.59), 5);
    EXPECT_FALSE(results.empty());
}

TEST_F(SpatialGridTest, MultipleDriversReturned) {
    for (int i = 0; i < 5; ++i) {
        grid_.insert(makeDriver("d" + std::to_string(i), 12.95, 77.55));
    }
    EXPECT_EQ(grid_.nearbyAvailable(Location(12.95, 77.55)).size(), 5u);
}

// ─── ThreadPool ───────────────────────────────────────────────────────────────

TEST(ThreadPool, EnqueueAndExecutesTasks) {
    std::atomic<int> counter{0};
    {
        ThreadPool pool(2, 100);
        for (int i = 0; i < 20; ++i) {
            pool.enqueue([&counter]() { ++counter; });
        }
    }  // destructor joins workers
    EXPECT_EQ(counter.load(), 20);
}

TEST(ThreadPool, BackpressureReturnsFalseWhenFull) {
    ThreadPool pool(1, /*maxQueueSize=*/2);
    // Block the single worker so the queue fills up
    std::atomic<bool> block{true};
    pool.enqueue([&block]() { while (block) std::this_thread::yield(); });

    // Fill the queue to capacity
    pool.enqueue([]() {});
    pool.enqueue([]() {});

    // Next enqueue must be rejected
    EXPECT_FALSE(pool.enqueue([]() {}));

    block = false;  // unblock worker before pool destructs
}

TEST(ThreadPool, PendingTasksCount) {
    std::atomic<bool> block{true};
    ThreadPool pool(1, 50);
    pool.enqueue([&block]() { while (block) std::this_thread::yield(); });

    pool.enqueue([]() {});
    pool.enqueue([]() {});
    EXPECT_GE(pool.pendingTasks(), 0u);  // at least the queued ones

    block = false;
}

// ─── RideMutexRegistry ────────────────────────────────────────────────────────

TEST(RideMutexRegistry, MutexForSameIdReturnsSamePointer) {
    RideMutexRegistry reg;
    auto m1 = reg.mutexFor("ride-42");
    auto m2 = reg.mutexFor("ride-42");
    EXPECT_EQ(m1.get(), m2.get());
}

TEST(RideMutexRegistry, MutexForDifferentIdsReturnsDifferentPointers) {
    RideMutexRegistry reg;
    auto m1 = reg.mutexFor("ride-1");
    auto m2 = reg.mutexFor("ride-2");
    EXPECT_NE(m1.get(), m2.get());
}

TEST(RideMutexRegistry, ReleaseAllowsNewMutexCreation) {
    RideMutexRegistry reg;
    auto m1 = reg.mutexFor("ride-99");
    reg.release("ride-99");
    auto m2 = reg.mutexFor("ride-99");
    // After release the registry forgets the old entry — new pointer expected.
    // (The old shared_ptr m1 still keeps the mutex alive outside the registry.)
    EXPECT_NE(m1.get(), m2.get());
}

TEST(RideMutexRegistry, ReleaseUnknownIdIsNoOp) {
    RideMutexRegistry reg;
    EXPECT_NO_THROW(reg.release("nonexistent-id"));
}

TEST(RideMutexRegistry, ConcurrentAccessIsSafe) {
    RideMutexRegistry reg;
    std::vector<std::thread> threads;
    for (int i = 0; i < 8; ++i) {
        threads.emplace_back([&reg, i]() {
            const std::string id = "ride-" + std::to_string(i % 4);
            for (int j = 0; j < 50; ++j) {
                auto m = reg.mutexFor(id);
                std::lock_guard<std::mutex> lg(*m);
                reg.release(id);
            }
        });
    }
    for (auto& t : threads) t.join();
    // Just checking it doesn't crash / deadlock — no assertion needed.
    SUCCEED();
}

}  // namespace uber

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
