#pragma once

#include <chrono>
#include <memory>
#include <mutex>
#include <random>
#include <vector>

#include "../core/models/Driver.h"

namespace uber {

class DispatchSystem;
class PricingEngine;
class SurgePricingStrategy;
class ThreadPool;

class RideSimulator {
public:
    RideSimulator(std::shared_ptr<DispatchSystem> dispatch,
                  std::shared_ptr<PricingEngine>  pricing,
                  std::shared_ptr<SurgePricingStrategy> surgeStrategy,
                  ThreadPool* threadPool);

    void simulate(int numRides, int numDrivers);

private:
    struct RandomLocation { double lat; double lng; };

    RandomLocation randomLocation();
    float          randomRating();
    void           registerDrivers(int count);
    void           registerRiders(int count);

    // Runs the full lifecycle of one ride: request → assign → in-progress → complete.
    // Called from a worker thread.  No coarse coordinator lock — each ride is independent
    // and DispatchSystem provides its own fine-grained locking internally.
    void runOneRide(int rideIndex);

    std::shared_ptr<DispatchSystem>       dispatch_;
    std::shared_ptr<PricingEngine>        pricing_;
    std::shared_ptr<SurgePricingStrategy> surgeStrategy_;
    ThreadPool*                           pool_;

    // RNG state — guarded by rngMutex_.
    std::mutex                           rngMutex_;
    std::mt19937                         rng_;
    std::uniform_real_distribution<double> latDist_;
    std::uniform_real_distribution<double> lngDist_;
    std::uniform_real_distribution<double> ratingDist_;
    std::bernoulli_distribution            premiumDist_;
    std::uniform_int_distribution<int>     tripMsDist_;

    std::chrono::steady_clock::time_point simStart_{};

    // Registered drivers kept alive for the duration of the simulation.
    std::vector<std::shared_ptr<Driver>> registeredDrivers_;

    // Ride completion times (seconds from simStart_) — guarded by completionMutex_.
    std::mutex           completionMutex_;
    std::vector<double>  rideCompletionOffsetsSeconds_;

    // Aggregate driver busy time for utilisation calculation — guarded by busyMutex_.
    std::mutex busyMutex_;
    double     totalDriverBusySeconds_{0.0};
};

}  // namespace uber
