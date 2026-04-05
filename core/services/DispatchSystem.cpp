#include "DispatchSystem.h"

#include <algorithm>

#include "../../engine/pricing/SurgePricingStrategy.h"
#include "../../engine/state/RideStateMachine.h"
#include "../../concurrency/RideLock.h"
#include "../models/Driver.h"
#include "../models/Ride.h"
#include "../models/Rider.h"
#include "DriverService.h"
#include "RiderService.h"

namespace uber {

DispatchSystem::DispatchSystem(std::shared_ptr<RiderService> riderService,
                               std::shared_ptr<DriverService> driverService,
                               std::shared_ptr<MatchingEngine> matchingEngine,
                               std::shared_ptr<PricingEngine> pricingEngine,
                               std::shared_ptr<IPricingStrategy> baselineStrategy,
                               std::shared_ptr<SurgePricingStrategy> surgeStrategy)
    : riderService_(std::move(riderService)),
      driverService_(std::move(driverService)),
      matchingEngine_(std::move(matchingEngine)),
      pricingEngine_(std::move(pricingEngine)),
      baselineStrategy_(std::move(baselineStrategy)),
      surgeStrategy_(std::move(surgeStrategy)) {}

void DispatchSystem::attachToRiderService() {
    riderService_->setDispatch(shared_from_this());
}

void DispatchSystem::registerRider(std::shared_ptr<Rider> rider) {
    riderService_->registerRider(std::move(rider));
}

void DispatchSystem::registerDriver(std::shared_ptr<Driver> driver) {
    if (!driver) return;
    std::lock_guard<std::mutex> lock(dispatchMutex_);
    driverService_->registerDriver(driver);
    matchingEngine_->registerDriver(std::move(driver));
}

int DispatchSystem::countActiveRides() const {
    int count = 0;
    for (const auto& ride : trackedRides_) {
        if (!ride) continue;
        const RideStatus s = ride->status();
        if (s == RideStatus::ASSIGNED || s == RideStatus::IN_PROGRESS) ++count;
    }
    return count;
}

void DispatchSystem::pruneCompletedRides(std::chrono::seconds ttl) {
    // Called under dispatchMutex_.
    const auto cutoff = std::chrono::system_clock::now() - ttl;
    trackedRides_.erase(
        std::remove_if(trackedRides_.begin(), trackedRides_.end(),
                       [&](const std::shared_ptr<Ride>& r) {
                           if (!r) return true;
                           const RideStatus s = r->status();
                           const bool terminal =
                               (s == RideStatus::COMPLETED || s == RideStatus::CANCELLED);
                           if (terminal && r->completedAt() < cutoff) {
                               // FIX: also evict the per-ride mutex to prevent unbounded
                               // growth in RideMutexRegistry::mutexes_.
                               rideMutexRegistry_.release(r->id());
                               return true;
                           }
                           return false;
                       }),
        trackedRides_.end());
}

std::shared_ptr<Ride> DispatchSystem::requestRide(const std::string& riderId,
                                                  const Location& pickup,
                                                  const Location& dropoff) {
    // ── Phase 1: read demand metrics and compute fare ──────────────────────
    // Hold dispatchMutex_ only for the lightweight read/compute phase.
    // The matching step (Phase 2) uses MatchingEngine's own internal lock —
    // there is no reason to hold dispatchMutex_ across a potentially slow
    // spatial lookup + driver selection.
    std::shared_ptr<Rider>            rider;
    std::shared_ptr<IPricingStrategy> strategy;
    double distanceKm = 0.0;
    double demandRatio = 0.0;
    double fare        = 0.0;
    bool   surge       = false;

    {
        std::lock_guard<std::mutex> lock(dispatchMutex_);

        pruneCompletedRides();

        rider = riderService_->findRider(riderId);
        if (!rider) return nullptr;

        distanceKm          = pickup.distanceTo(dropoff);
        const int activeRides  = countActiveRides();
        const int availDrivers = driverService_->countAvailableDrivers();

        // FIX: pass a normalised ratio — independent of absolute fleet size.
        demandRatio = (availDrivers > 0)
                          ? static_cast<double>(activeRides) /
                                static_cast<double>(availDrivers)
                          : 1.0;
        surge    = (demandRatio > 0.7);
        strategy = surge
                       ? static_cast<std::shared_ptr<IPricingStrategy>>(surgeStrategy_)
                       : baselineStrategy_;

        // Snapshot the fare while we still hold the lock (demand can change).
        fare = strategy->calculateFare(distanceKm, demandRatio);
    }
    // dispatchMutex_ released — MatchingEngine acquires its own lock internally.

    // ── Phase 2: match rider to a driver (MatchingEngine is self-locking) ──
    auto ride = matchingEngine_->requestRide(rider, pickup, dropoff);
    if (!ride) return nullptr;

    // ── Phase 3: stamp fare + transition state under the per-ride lock ─────
    {
        const std::shared_ptr<std::mutex> rideMutex = rideMutexRegistry_.mutexFor(ride->id());
        RideLock rideLock(rideMutex);

        ride->setFare(fare);
        ride->setSurgeApplied(surge);
        RideStateMachine::transition(ride, RideStatus::ASSIGNED);
    }

    // ── Phase 4: update driver/rider state + push to tracking list ─────────
    const auto driver = ride->driver();
    if (!driver) return nullptr;

    driver->setCurrentRide(ride);
    driver->setAvailable(false);

    {
        std::lock_guard<std::mutex> lock(dispatchMutex_);
        rider->addRideToHistory(ride);
        trackedRides_.push_back(ride);
    }

    return ride;
}

}  // namespace uber
