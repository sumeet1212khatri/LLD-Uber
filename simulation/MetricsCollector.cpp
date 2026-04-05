#include "MetricsCollector.h"

#include <algorithm>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>

namespace uber {

MetricsCollector& MetricsCollector::instance() {
    static MetricsCollector collector;
    return collector;
}

void MetricsCollector::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    totalRidesPlanned_       = 0;
    completed_               = 0;
    cancelled_               = 0;
    totalWaitSeconds_        = 0.0;
    totalFare_               = 0.0;
    surgeRideCount_          = 0;
    driverUtilizationPercent_ = 0.0;
    simulationWallSeconds_   = 0.0;
    waitSamplesSec_.clear();
    waitSamplesDirty_        = false;
    ridesPerMinute_.clear();
    driverLats_.clear();
    driverLngs_.clear();
    driverSurgeHot_.clear();
}

void MetricsCollector::beginSimulation(int totalRidesPlanned) {
    std::lock_guard<std::mutex> lock(mutex_);
    totalRidesPlanned_ = totalRidesPlanned;
}

void MetricsCollector::recordRide(const std::string& /*rideId*/,
                                   double waitTimeSeconds,
                                   double fareAmount,
                                   bool isSurge) {
    std::lock_guard<std::mutex> lock(mutex_);
    ++completed_;
    totalWaitSeconds_ += waitTimeSeconds;
    totalFare_        += fareAmount;
    if (isSurge) ++surgeRideCount_;
    waitSamplesSec_.push_back(waitTimeSeconds);
    waitSamplesDirty_ = true;
}

void MetricsCollector::recordCancellation() {
    std::lock_guard<std::mutex> lock(mutex_);
    ++cancelled_;
}

void MetricsCollector::setDriverUtilizationPercent(double percent) {
    std::lock_guard<std::mutex> lock(mutex_);
    driverUtilizationPercent_ = percent;
}

void MetricsCollector::setSimulationWallSeconds(double seconds) {
    std::lock_guard<std::mutex> lock(mutex_);
    simulationWallSeconds_ = seconds;
}

void MetricsCollector::setRidesPerMinuteBuckets(std::vector<int> buckets) {
    std::lock_guard<std::mutex> lock(mutex_);
    ridesPerMinute_ = std::move(buckets);
}

void MetricsCollector::setDriverMapDots(std::vector<double> lats,
                                        std::vector<double> lngs,
                                        std::vector<bool> surgeHot) {
    std::lock_guard<std::mutex> lock(mutex_);
    driverLats_     = std::move(lats);
    driverLngs_     = std::move(lngs);
    driverSurgeHot_ = std::move(surgeHot);
}

// Lazy sort — O(n log n) once, then O(1) per call until new samples arrive.
double MetricsCollector::percentileMs(double p) const {
    if (waitSamplesSec_.empty()) return 0.0;
    if (waitSamplesDirty_) {
        std::sort(waitSamplesSec_.begin(), waitSamplesSec_.end());
        waitSamplesDirty_ = false;
    }
    const std::size_t idx = static_cast<std::size_t>(
        p * static_cast<double>(waitSamplesSec_.size() - 1));
    return waitSamplesSec_[idx] * 1000.0; // convert to milliseconds
}

void MetricsCollector::printReport() const {
    std::lock_guard<std::mutex> lock(mutex_);

    const double avgWaitMs =
        completed_ > 0
            ? (totalWaitSeconds_ / static_cast<double>(completed_)) * 1000.0
            : 0.0;
    const double avgFare =
        completed_ > 0 ? totalFare_ / static_cast<double>(completed_) : 0.0;

    const double p50 = percentileMs(0.50);
    const double p95 = percentileMs(0.95);
    const double p99 = percentileMs(0.99);

    std::cout << '\n';
    std::cout << "Simulating " << totalRidesPlanned_ << " rides...\n";
    std::cout << "✅ Completed: " << completed_
              << " | ❌ Cancelled: " << cancelled_ << '\n';

    std::cout << std::fixed << std::setprecision(2);
    std::cout << "\n── Dispatch latency ──────────────────────\n";
    std::cout << "   Avg:  " << avgWaitMs  << " ms\n";
    std::cout << "   P50:  " << p50        << " ms\n";
    std::cout << "   P95:  " << p95        << " ms\n";
    std::cout << "   P99:  " << p99        << " ms\n";

    std::cout << "\n── System metrics ────────────────────────\n";
    std::cout << std::setprecision(1);
    std::cout << "🚗 Driver utilization:  " << driverUtilizationPercent_ << "%\n";
    std::cout << "💥 Surge activated:     " << surgeRideCount_ << " rides\n";
    std::cout << std::setprecision(2);
    std::cout << "💰 Avg fare:            ₹" << avgFare << "\n";
    std::cout << std::setprecision(2);
    std::cout << "⏱  Wall time:           " << simulationWallSeconds_ << " s\n";
    std::cout << std::flush;
}

void MetricsCollector::writeFrontendJavaScript(const std::string& filePath) const {
    std::vector<int>    rpmCopy;
    double avgWaitMs = 0.0, avgFare = 0.0;
    double p50 = 0.0, p95 = 0.0, p99 = 0.0;
    std::int64_t completed = 0, cancelled = 0, surgeCount = 0;
    int    totalPlanned = 0;
    double util = 0.0, wallSec = 0.0;
    std::vector<double> lats, lngs;
    std::vector<bool>   hot;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        rpmCopy      = ridesPerMinute_;
        completed    = completed_;
        cancelled    = cancelled_;
        surgeCount   = surgeRideCount_;
        totalPlanned = totalRidesPlanned_;
        util         = driverUtilizationPercent_;
        wallSec      = simulationWallSeconds_;
        lats         = driverLats_;
        lngs         = driverLngs_;
        hot          = driverSurgeHot_;
        if (completed_ > 0) {
            avgWaitMs = (totalWaitSeconds_ / static_cast<double>(completed_)) * 1000.0;
            avgFare   = totalFare_ / static_cast<double>(completed_);
        }
        p50 = percentileMs(0.50);
        p95 = percentileMs(0.95);
        p99 = percentileMs(0.99);
    }

    std::ostringstream js;
    js << std::fixed;
    js << "window.UBER_SIM_METRICS = {\n";
    js << "  totalRides: "          << totalPlanned                          << ",\n";
    js << "  completed: "           << completed                             << ",\n";
    js << "  cancelled: "           << cancelled                             << ",\n";
    js << "  avgWaitMs: "           << std::setprecision(2) << avgWaitMs     << ",\n";
    js << "  p50DispatchMs: "       << std::setprecision(2) << p50           << ",\n";
    js << "  p95DispatchMs: "       << std::setprecision(2) << p95           << ",\n";
    js << "  p99DispatchMs: "       << std::setprecision(2) << p99           << ",\n";
    js << "  driverUtilization: "   << std::setprecision(2) << util          << ",\n";
    js << "  surgeEvents: "         << surgeCount                            << ",\n";
    js << "  avgFare: "             << std::setprecision(2) << avgFare       << ",\n";
    js << "  simulationWallSeconds: "<< std::setprecision(4) << wallSec      << ",\n";
    js << "  ridesPerMinute: [";
    for (std::size_t i = 0; i < rpmCopy.size(); ++i) {
        if (i > 0) js << ", ";
        js << rpmCopy[i];
    }
    js << "],\n";
    js << "  driverDots: [\n";
    for (std::size_t i = 0; i < lats.size() && i < lngs.size(); ++i) {
        const bool s = i < hot.size() ? hot[i] : false;
        js << "    { lat: " << std::setprecision(6) << lats[i]
           << ", lng: " << lngs[i]
           << ", surge: " << (s ? "true" : "false") << " }";
        if (i + 1 < lats.size()) js << ",";
        js << "\n";
    }
    js << "  ]\n";
    js << "};\n";

    std::ofstream out(filePath.c_str(), std::ios::binary | std::ios::trunc);
    if (!out) {
        std::cerr << "Warning: could not write " << filePath << '\n';
        return;
    }
    out << js.str();
}

}  // namespace uber
