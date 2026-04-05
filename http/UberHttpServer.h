#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <vector>

// Forward-declare to keep httplib out of every translation unit that includes this header.
namespace httplib { class Server; }

namespace uber {

class DispatchSystem;
class DriverService;
class RiderService;
class ThreadPool;
class Driver;

// ─── UberHttpServer ─────────────────────────────────────────────────────────
//
// Wraps the Uber dispatch engine in an HTTP REST layer suitable for load testing.
//
// On construction it pre-seeds the system with `numDrivers` drivers and
// `numRiders` riders so the benchmark can fire immediately without a separate
// setup step.
//
// Routes
//   POST /ride/request  — dispatch a ride (benchmark target)
//   GET  /health        — liveness check
//   GET  /metrics       — live atomic counters (JSON)
//   POST /reset         — zero counters between benchmark runs
//
// Thread-safety
//   All route handlers are invoked concurrently by httplib's internal thread
//   pool.  DispatchSystem is already thread-safe; the server adds its own
//   per-instance atomics and a thin mutex around the RNG.
// ─────────────────────────────────────────────────────────────────────────────
class UberHttpServer {
public:
    struct Config {
        int numDrivers   = 500;   // pre-seeded driver count
        int numRiders    = 1000;  // pre-seeded rider count
        int httpThreads  = 16;    // httplib listener thread pool size
    };

    UberHttpServer(std::shared_ptr<DispatchSystem> dispatch,
                   std::shared_ptr<DriverService>  driverService,
                   std::shared_ptr<RiderService>   riderService,
                   ThreadPool*                     completionPool,
                   const Config&                   cfg = {});
    ~UberHttpServer();

    // Blocks the calling thread until stop() is called (or SIGINT is received).
    void listen(const std::string& host = "0.0.0.0", int port = 8080);
    void stop();

    // Thread-safe live counters (used by /metrics and printed at shutdown).
    int64_t totalRequests()        const noexcept { return totalRequests_.load(std::memory_order_relaxed); }
    int64_t successfulDispatches() const noexcept { return successDispatches_.load(std::memory_order_relaxed); }
    int64_t failedDispatches()     const noexcept { return failedDispatches_.load(std::memory_order_relaxed); }

private:
    void seedDrivers(int count);
    void seedRiders(int count);
    void setupRoutes();

    // Returns a uniformly-random pre-seeded rider ID.  Thread-safe.
    std::string pickRiderId();
    // Returns a random Bangalore-area coordinate.  Thread-safe.
    double randLat();
    double randLng();

    std::shared_ptr<DispatchSystem> dispatch_;
    std::shared_ptr<DriverService>  driverService_;
    std::shared_ptr<RiderService>   riderService_;
    ThreadPool*                     completionPool_;  // non-owning

    std::unique_ptr<httplib::Server> srv_;
    Config cfg_;

    // Kept alive for the duration of the server (drivers_ are shared_ptrs in
    // the dispatch system — they must not be destroyed while requests are in flight).
    std::vector<std::shared_ptr<Driver>> drivers_;
    std::vector<std::string>             riderIds_;

    // RNG state — all access guarded by rngMutex_.
    std::mutex                             rngMutex_;
    std::mt19937                           rng_;
    std::uniform_int_distribution<int>     riderDist_;
    std::uniform_real_distribution<double> latDist_{12.90, 13.10};
    std::uniform_real_distribution<double> lngDist_{77.50, 77.70};

    // Atomics for /metrics — relaxed loads/stores are fine (eventual consistency).
    std::atomic<int64_t> totalRequests_   {0};
    std::atomic<int64_t> successDispatches_{0};
    std::atomic<int64_t> failedDispatches_ {0};
};

}  // namespace uber
