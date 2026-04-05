// engine/matching/MatchingEngine.cpp
//
// FIX (v2): Prevent double-dispatch race condition.
//
// Original race:
//   1. Thread A: snapshotCandidates() returns driver D (available=true) — lock released.
//   2. Thread B: snapshotCandidates() also sees D (still available=true).
//   3. Both threads return the same driver → same driver assigned to two rides.
//
// Fix: after DriverSelector picks a winner, re-acquire driversMutex_, check that
// the chosen driver is still available, and mark it unavailable atomically before
// returning.  If the driver was stolen by another thread in the window, return nullptr
// so the caller retries (DispatchSystem will surface this as a "no driver" response,
// which is the correct behaviour — the client can retry immediately).

#include "MatchingEngine.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <sstream>

#include "../../core/models/Driver.h"
#include "../../core/models/Location.h"
#include "../../core/models/Ride.h"
#include "../../core/models/Rider.h"
#include "DriverSelector.h"

namespace uber {

namespace {

std::string makeRideId() {
    static std::atomic<std::uint64_t> counter{0};
    std::ostringstream oss;
    oss << "ride-" << ++counter;
    return oss.str();
}

}  // namespace

// Bangalore bounding box: lat [12.9, 13.1], lng [77.5, 77.7].
// 10x10 grid → each cell ≈ 2.2 km × 2.2 km.
MatchingEngine::MatchingEngine()
    : grid_(12.9, 13.1, 77.5, 77.7, 10, 10) {}

void MatchingEngine::registerDriver(std::shared_ptr<Driver> driver) {
    if (!driver) return;
    std::lock_guard<std::mutex> lock(driversMutex_);
    drivers_.push_back(driver);
    grid_.insert(driver);
}

void MatchingEngine::onDriverLocationUpdate(const std::shared_ptr<Driver>& driver) {
    if (!driver) return;
    std::lock_guard<std::mutex> lock(driversMutex_);
    grid_.updatePosition(driver);
}

std::vector<std::shared_ptr<Driver>> MatchingEngine::snapshotCandidates(
    const Location& pickup) {
    std::lock_guard<std::mutex> lock(driversMutex_);

    // Grid path: O(k), k = drivers in nearby cells.
    std::vector<std::shared_ptr<Driver>> candidates = grid_.nearbyAvailable(pickup, 3);

    // Full-scan fallback: triggered only when all cells within 3 rings are empty.
    if (candidates.empty()) {
        candidates.reserve(drivers_.size());
        for (const auto& d : drivers_) {
            if (d && d->isAvailable()) candidates.push_back(d);
        }
    }
    return candidates;
}

std::shared_ptr<Ride> MatchingEngine::requestRide(const std::shared_ptr<Rider>& rider,
                                                  const Location& pickup,
                                                  const Location& dropoff) {
    if (!rider) return nullptr;

    std::vector<std::shared_ptr<Driver>> candidates = snapshotCandidates(pickup);
    if (candidates.empty()) return nullptr;

    // DriverSelector uses Rider::location() as the pickup reference point.
    // Temporarily override so distance is computed from the actual pickup.
    const Location savedLocation = rider->location();
    rider->setLocation(pickup);

    PremiumDriverSelector  premiumSelector;
    StandardDriverSelector standardSelector;
    IDriverSelector* selector = (rider->tier() == RiderTier::PREMIUM)
                                    ? static_cast<IDriverSelector*>(&premiumSelector)
                                    : static_cast<IDriverSelector*>(&standardSelector);

    std::shared_ptr<Driver> chosen = selector->selectDriver(rider, candidates);
    rider->setLocation(savedLocation);

    if (!chosen) return nullptr;

    // ── Race condition fix ────────────────────────────────────────────────
    // Between snapshotCandidates() and here, another thread may have already
    // claimed `chosen`.  Re-acquire the lock, verify it is still available,
    // and mark it unavailable atomically before releasing.
    {
        std::lock_guard<std::mutex> lock(driversMutex_);
        if (!chosen->isAvailable()) {
            // Driver was stolen — caller receives nullptr and can surface a
            // "no driver" response.  No silent double-booking.
            return nullptr;
        }
        // Mark unavailable under lock so no other thread can claim this driver
        // between now and DispatchSystem's Phase 4 assignment.
        chosen->setAvailable(false);
    }

    auto ride = std::make_shared<Ride>();
    ride->setId(makeRideId());
    ride->setRider(rider);
    ride->setDriver(chosen);
    ride->setPickup(pickup);
    ride->setDropoff(dropoff);
    ride->setStatus(RideStatus::REQUESTED);
    ride->setFare(0.0);
    ride->setRequestedAt(std::chrono::system_clock::now());
    return ride;
}

}  // namespace uber
