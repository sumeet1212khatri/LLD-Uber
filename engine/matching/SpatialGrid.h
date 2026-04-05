#pragma once

#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../../core/models/Location.h"

namespace uber {

class Driver;

// Uniform-grid spatial index over a lat/lng bounding box.
// Divides the city into rows x cols cells of equal size.
// insert/remove/updatePosition are O(1).
// nearbyAvailable scans only the cell containing 'center' plus expanding rings —
// O(k) where k = drivers in scanned cells, k << n for realistic city distributions.
// Thread-safety: NOT thread-safe — callers must hold an appropriate external lock.
class SpatialGrid {
public:
    SpatialGrid(double latMin, double latMax,
                double lngMin, double lngMax,
                int rows, int cols);

    // Insert a driver into the cell corresponding to its current location.
    void insert(const std::shared_ptr<Driver>& driver);

    // Remove a driver from the grid by id (O(cell_size), typically O(1) amortised).
    void remove(const std::string& driverId);

    // Re-insert the driver at its updated location.  Call after every location update.
    void updatePosition(const std::shared_ptr<Driver>& driver);

    // Returns available drivers in the cell of 'center' and up to maxRings surrounding
    // rings.  Expands ring-by-ring and stops as soon as any candidates are found so that
    // the scan set stays as small as possible.
    std::vector<std::shared_ptr<Driver>> nearbyAvailable(const Location& center,
                                                          int maxRings = 3) const;

private:
    std::pair<int, int> cellFor(double lat, double lng) const;
    std::pair<int, int> cellFor(const Location& loc) const;

    double latMin_, latMax_, lngMin_, lngMax_;
    int    rows_,   cols_;
    double cellLatSize_, cellLngSize_;

    using Cell = std::vector<std::shared_ptr<Driver>>;
    std::vector<std::vector<Cell>> grid_;                              // [row][col]
    std::unordered_map<std::string, std::pair<int,int>> driverCell_;   // id → (row,col)
};

}  // namespace uber
