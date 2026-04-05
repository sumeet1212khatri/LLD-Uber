// engine/pricing/SurgePricingStrategy.h
// Replace:   double calculateFare(double distanceKm, int demandLevel) const override;
// With:      double calculateFare(double distanceKm, double demandRatio) const override;

// -----------------------------------------------------------------------
// engine/pricing/SurgePricingStrategy.cpp   (FULL REPLACEMENT)
// -----------------------------------------------------------------------
#include "SurgePricingStrategy.h"

#include <algorithm>

namespace uber {

SurgePricingStrategy::SurgePricingStrategy(double baseFare) : BasePricingStrategy(baseFare) {}

// demandRatio = activeRides / availableDrivers (supplied by DispatchSystem).
// Multiplier is clamped to [1.0, 3.0] so fares never become absurd at extreme ratios.
// Example:
//   ratio 0.7 → multiplier 1.35  (35 % surge)
//   ratio 1.0 → multiplier 1.50
//   ratio 2.0 → multiplier 2.50  (capped below 3.0)
double SurgePricingStrategy::calculateFare(double distanceKm, double demandRatio) const {
    const double surgeMultiplier = std::clamp(1.0 + (demandRatio * 0.5), 1.0, 3.0);
    return baseFare_ + (distanceKm * 1.5 * surgeMultiplier);
}

}  // namespace uber
