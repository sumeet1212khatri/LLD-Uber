#pragma once

namespace uber {

// demandRatio = activeRides / availableDrivers.
// 0.0  = no demand, supply is ample.
// 1.0+ = demand equals or exceeds supply (surge territory).
// Passing a normalised ratio instead of a raw count keeps this interface
// independent of fleet size — a strategy doesn't need to know whether
// there are 5 or 500 drivers in the system.
class IPricingStrategy {
public:
    virtual ~IPricingStrategy() = default;

    virtual double calculateFare(double distanceKm, double demandRatio) const = 0;
};

}  // namespace uber
