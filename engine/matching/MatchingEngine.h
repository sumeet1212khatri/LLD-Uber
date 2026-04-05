#pragma once

#include <memory>
#include <mutex>
#include <vector>

#include "../../core/interfaces/IMatchingEngine.h"
#include "SpatialGrid.h"

namespace uber {

class Driver;

// MatchingEngine uses a SpatialGrid for O(k) nearest-driver lookup (k = drivers in
// nearby cells) instead of an O(n) full scan.  Falls back to full scan only when the
// grid returns no candidates within maxRings.
class MatchingEngine : public IMatchingEngine {
public:
    MatchingEngine();
    ~MatchingEngine() override = default;

    // Register a driver and insert it into the spatial index.
    void registerDriver(std::shared_ptr<Driver> driver);

    // Update the driver's cell in the spatial index after a location change.
    void onDriverLocationUpdate(const std::shared_ptr<Driver>& driver);

    std::shared_ptr<Ride> requestRide(const std::shared_ptr<Rider>& rider,
                                      const Location& pickup,
                                      const Location& dropoff) override;

private:
    // Returns available candidates near 'pickup' via the grid, falling back to full
    // scan over drivers_ if the grid returns empty.
    std::vector<std::shared_ptr<Driver>> snapshotCandidates(const Location& pickup);

    mutable std::mutex driversMutex_;
    std::vector<std::shared_ptr<Driver>> drivers_; // authoritative list for fallback
    SpatialGrid grid_;                             // spatial index (guarded by driversMutex_)
};

}  // namespace uber
