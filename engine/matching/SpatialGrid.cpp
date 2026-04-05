#include "SpatialGrid.h"

#include <algorithm>
#include <cmath>

#include "../../core/models/Driver.h"

namespace uber {

SpatialGrid::SpatialGrid(double latMin, double latMax,
                         double lngMin, double lngMax,
                         int rows, int cols)
    : latMin_(latMin), latMax_(latMax),
      lngMin_(lngMin), lngMax_(lngMax),
      rows_(rows), cols_(cols),
      cellLatSize_((latMax - latMin) / static_cast<double>(rows)),
      cellLngSize_((lngMax - lngMin) / static_cast<double>(cols)),
      grid_(static_cast<std::size_t>(rows),
            std::vector<Cell>(static_cast<std::size_t>(cols))) {}

std::pair<int, int> SpatialGrid::cellFor(double lat, double lng) const {
    int row = static_cast<int>((lat - latMin_) / cellLatSize_);
    int col = static_cast<int>((lng - lngMin_) / cellLngSize_);
    row = std::clamp(row, 0, rows_ - 1);
    col = std::clamp(col, 0, cols_ - 1);
    return {row, col};
}

std::pair<int, int> SpatialGrid::cellFor(const Location& loc) const {
    return cellFor(loc.latitude(), loc.longitude());
}

void SpatialGrid::insert(const std::shared_ptr<Driver>& driver) {
    if (!driver) return;
    const auto [row, col] = cellFor(driver->location());
    grid_[static_cast<std::size_t>(row)][static_cast<std::size_t>(col)].push_back(driver);
    driverCell_[driver->id()] = {row, col};
}

void SpatialGrid::remove(const std::string& driverId) {
    const auto it = driverCell_.find(driverId);
    if (it == driverCell_.end()) return;
    const auto [row, col] = it->second;
    auto& cell = grid_[static_cast<std::size_t>(row)][static_cast<std::size_t>(col)];
    cell.erase(
        std::remove_if(cell.begin(), cell.end(),
                       [&driverId](const std::shared_ptr<Driver>& d) {
                           return d && d->id() == driverId;
                       }),
        cell.end());
    driverCell_.erase(it);
}

void SpatialGrid::updatePosition(const std::shared_ptr<Driver>& driver) {
    if (!driver) return;
    remove(driver->id());
    insert(driver);
}

std::vector<std::shared_ptr<Driver>> SpatialGrid::nearbyAvailable(const Location& center,
                                                                    int maxRings) const {
    const auto [centerRow, centerCol] = cellFor(center);
    std::vector<std::shared_ptr<Driver>> result;

    for (int ring = 0; ring <= maxRings; ++ring) {
        for (int dr = -ring; dr <= ring; ++dr) {
            for (int dc = -ring; dc <= ring; ++dc) {
                // Process only the outermost border of each ring to avoid re-scanning
                // cells from inner rings.
                if (std::abs(dr) != ring && std::abs(dc) != ring) continue;
                const int r = centerRow + dr;
                const int c = centerCol + dc;
                if (r < 0 || r >= rows_ || c < 0 || c >= cols_) continue;
                for (const auto& d : grid_[static_cast<std::size_t>(r)]
                                          [static_cast<std::size_t>(c)]) {
                    if (d && d->isAvailable()) result.push_back(d);
                }
            }
        }
        // Stop expanding as soon as we have at least one candidate.
        if (!result.empty()) break;
    }
    return result;
}

}  // namespace uber
