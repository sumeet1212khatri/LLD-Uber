#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace uber {

class RideMutexRegistry {
public:
    // Returns (creating if needed) the mutex for this ride ID.
    std::shared_ptr<std::mutex> mutexFor(const std::string& rideId);

    // Release the mutex entry for a terminal ride.
    // Safe to call even if rideId was never registered.
    // FIX: Without this, every completed/cancelled ride leaves a dead entry
    //      in mutexes_ forever — unbounded memory growth in long simulations.
    void release(const std::string& rideId);

private:
    std::mutex registryMutex_;
    std::unordered_map<std::string, std::shared_ptr<std::mutex>> mutexes_;
};

class RideLock {
public:
    explicit RideLock(std::mutex& mutex);
    explicit RideLock(const std::shared_ptr<std::mutex>& mutex);

    RideLock(const RideLock&)            = delete;
    RideLock& operator=(const RideLock&) = delete;

    RideLock(RideLock&&) noexcept            = default;
    RideLock& operator=(RideLock&&) noexcept = default;

    ~RideLock() = default;

private:
    std::unique_lock<std::mutex> lock_;
};

}  // namespace uber
