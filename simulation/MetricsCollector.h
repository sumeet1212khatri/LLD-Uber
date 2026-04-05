#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace uber {

// Singleton metrics aggregator.  All public methods are thread-safe.
// Tracks dispatch latency samples and computes P50/P95/P99 on demand.
class MetricsCollector {
public:
    static MetricsCollector& instance();

    MetricsCollector(const MetricsCollector&)            = delete;
    MetricsCollector& operator=(const MetricsCollector&) = delete;

    void reset();
    void beginSimulation(int totalRidesPlanned);

    // Record a completed ride.  waitTimeSeconds is request→dispatch latency.
    void recordRide(const std::string& rideId,
                    double waitTimeSeconds,
                    double fareAmount,
                    bool isSurge);

    void recordCancellation();
    void setDriverUtilizationPercent(double percent);
    void setSimulationWallSeconds(double seconds);
    void setRidesPerMinuteBuckets(std::vector<int> buckets);
    void setDriverMapDots(std::vector<double> lats,
                          std::vector<double> lngs,
                          std::vector<bool> surgeHot);

    // Print structured report including P50/P95/P99 dispatch latency.
    void printReport() const;

    void writeFrontendJavaScript(const std::string& filePath) const;

private:
    MetricsCollector() = default;

    // Compute percentile p ∈ [0,1] over sorted waitSamplesSec_.
    // Must be called under mutex_.
    double percentileMs(double p) const;

    mutable std::mutex mutex_;

    int           totalRidesPlanned_{0};
    std::int64_t  completed_{0};
    std::int64_t  cancelled_{0};
    double        totalWaitSeconds_{0.0};
    double        totalFare_{0.0};
    std::int64_t  surgeRideCount_{0};
    double        driverUtilizationPercent_{0.0};
    double        simulationWallSeconds_{0.0};

    // Raw latency samples (seconds) — sorted lazily when percentile is requested.
    mutable std::vector<double> waitSamplesSec_;
    mutable bool                waitSamplesDirty_{false};

    std::vector<int>    ridesPerMinute_;
    std::vector<double> driverLats_;
    std::vector<double> driverLngs_;
    std::vector<bool>   driverSurgeHot_;
};

}  // namespace uber
