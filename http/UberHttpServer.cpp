// http/UberHttpServer.cpp
//
// cpp-httplib is included HERE (not in the header) so the ~3 000-line template
// expansion only happens in this one translation unit.  Build time stays sane.

// Increase httplib's internal listener thread-pool from the default (hardware_concurrency)
// to match our Config::httpThreads.  Must be defined before the include.
#define CPPHTTPLIB_THREAD_POOL_COUNT 16

#include "UberHttpServer.h"
#include "httplib.h"  // single-header — download from https://github.com/yhirose/cpp-httplib

#include <chrono>
#include <sstream>
#include <stdexcept>

#include "../concurrency/ThreadPool.h"
#include "../core/models/Driver.h"
#include "../core/models/Location.h"
#include "../core/models/Ride.h"
#include "../core/models/Rider.h"
#include "../core/services/DispatchSystem.h"
#include "../core/services/DriverService.h"
#include "../core/services/RiderService.h"
#include "../engine/state/RideStateMachine.h"

namespace uber {

// ─── Construction / seeding ─────────────────────────────────────────────────

UberHttpServer::UberHttpServer(std::shared_ptr<DispatchSystem> dispatch,
                               std::shared_ptr<DriverService>  driverService,
                               std::shared_ptr<RiderService>   riderService,
                               ThreadPool*                     completionPool,
                               const Config&                   cfg)
    : dispatch_(std::move(dispatch)),
      driverService_(std::move(driverService)),
      riderService_(std::move(riderService)),
      completionPool_(completionPool),
      srv_(std::make_unique<httplib::Server>()),
      cfg_(cfg),
      rng_(std::random_device{}()) {

    seedDrivers(cfg_.numDrivers);
    seedRiders(cfg_.numRiders);

    riderDist_ = std::uniform_int_distribution<int>(
        0, static_cast<int>(riderIds_.size()) - 1);

    setupRoutes();
}

UberHttpServer::~UberHttpServer() { stop(); }

void UberHttpServer::seedDrivers(int count) {
    drivers_.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        auto driver = std::make_shared<Driver>(
            "http-driver-" + std::to_string(i),
            "Driver "       + std::to_string(i),
            4.5f,
            Location(randLat(), randLng()),
            true,
            nullptr);
        drivers_.push_back(driver);
        dispatch_->registerDriver(driver);
    }
}

void UberHttpServer::seedRiders(int count) {
    riderIds_.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        const std::string id = "http-rider-" + std::to_string(i);
        riderIds_.push_back(id);
        const RiderTier tier = (i % 5 == 0) ? RiderTier::PREMIUM : RiderTier::STANDARD;
        dispatch_->registerRider(std::make_shared<Rider>(
            id, "Rider " + std::to_string(i), tier, Location(randLat(), randLng())));
    }
}

// ─── Thread-safe RNG helpers ─────────────────────────────────────────────────

std::string UberHttpServer::pickRiderId() {
    std::lock_guard<std::mutex> lock(rngMutex_);
    return riderIds_[static_cast<std::size_t>(riderDist_(rng_))];
}

double UberHttpServer::randLat() {
    std::lock_guard<std::mutex> lock(rngMutex_);
    return latDist_(rng_);
}

double UberHttpServer::randLng() {
    std::lock_guard<std::mutex> lock(rngMutex_);
    return lngDist_(rng_);
}

// ─── Minimal JSON helpers (no external dependency) ───────────────────────────

namespace {

// Extract a JSON double value: {"key": 1.23, ...}  Returns defaultVal if absent.
double jsonDouble(const std::string& body, const std::string& key, double defaultVal = 0.0) {
    const std::string needle = "\"" + key + "\"";
    const auto kPos = body.find(needle);
    if (kPos == std::string::npos) return defaultVal;
    const auto colon = body.find(':', kPos + needle.size());
    if (colon == std::string::npos) return defaultVal;
    try { return std::stod(body.substr(colon + 1)); }
    catch (...) { return defaultVal; }
}

// Extract a JSON string value: {"key": "value", ...}  Returns defaultVal if absent.
std::string jsonString(const std::string& body, const std::string& key,
                       const std::string& defaultVal = "") {
    const std::string needle = "\"" + key + "\"";
    const auto kPos = body.find(needle);
    if (kPos == std::string::npos) return defaultVal;
    const auto colon = body.find(':', kPos + needle.size());
    if (colon == std::string::npos) return defaultVal;
    const auto q1 = body.find('"', colon + 1);
    if (q1 == std::string::npos) return defaultVal;
    const auto q2 = body.find('"', q1 + 1);
    if (q2 == std::string::npos) return defaultVal;
    return body.substr(q1 + 1, q2 - q1 - 1);
}

}  // namespace

// ─── Route setup ─────────────────────────────────────────────────────────────

void UberHttpServer::setupRoutes() {

    // ── POST /ride/request ────────────────────────────────────────────────
    //
    // Benchmark target.  Dispatches one ride and returns JSON immediately.
    // The ride lifecycle (IN_PROGRESS → COMPLETED + driver release) is handed
    // off to completionPool_ so it does not block the HTTP response path.
    //
    // Request body (all fields optional — server fills missing ones randomly):
    //   {"rider_id":"http-rider-42",
    //    "pickup_lat":12.97,"pickup_lng":77.59,
    //    "dropoff_lat":13.02,"dropoff_lng":77.61}
    //
    // Success 200:
    //   {"status":"ok","ride_id":"ride-7","driver_id":"http-driver-3",
    //    "fare":312.40,"surge":false,"dispatch_ms":1.23}
    //
    // No driver 503:
    //   {"status":"no_driver","message":"No available driver near pickup"}
    srv_->Post("/ride/request", [this](const httplib::Request& req,
                                       httplib::Response&       res) {
        totalRequests_.fetch_add(1, std::memory_order_relaxed);

        const auto t0 = std::chrono::steady_clock::now();

        // ── Parse request body (fall back to random values for wrk runs) ──
        const std::string& body = req.body;

        std::string riderId = jsonString(body, "rider_id");
        if (riderId.empty()) riderId = pickRiderId();

        double pickupLat  = jsonDouble(body, "pickup_lat");
        double pickupLng  = jsonDouble(body, "pickup_lng");
        double dropoffLat = jsonDouble(body, "dropoff_lat");
        double dropoffLng = jsonDouble(body, "dropoff_lng");

        // If any coordinate is zero (absent from JSON), randomise it.
        // Doing it inside one lock acquisition avoids four separate lock/unlock cycles.
        {
            std::lock_guard<std::mutex> lock(rngMutex_);
            if (pickupLat  == 0.0) pickupLat  = latDist_(rng_);
            if (pickupLng  == 0.0) pickupLng  = lngDist_(rng_);
            if (dropoffLat == 0.0) dropoffLat = latDist_(rng_);
            if (dropoffLng == 0.0) dropoffLng = lngDist_(rng_);
        }

        // ── Dispatch ──────────────────────────────────────────────────────
        auto ride = dispatch_->requestRide(
            riderId,
            Location(pickupLat,  pickupLng),
            Location(dropoffLat, dropoffLng));

        const double dispatchMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - t0).count();

        if (!ride) {
            failedDispatches_.fetch_add(1, std::memory_order_relaxed);
            res.status = 503;
            res.set_content(
                R"({"status":"no_driver","message":"No available driver near pickup"})",
                "application/json");
            return;
        }

        successDispatches_.fetch_add(1, std::memory_order_relaxed);

        // Capture scalars before handing the ride to another thread.
        const std::string rideId   = ride->id();
        const std::string driverId = ride->driver() ? ride->driver()->id() : "unknown";
        const double      fare     = ride->fare();
        const bool        surge    = ride->surgeApplied();

        // ── Async ride completion ─────────────────────────────────────────
        //
        // Transition ASSIGNED → IN_PROGRESS → COMPLETED and mark the driver
        // available again.  No sleep — we care about dispatch throughput, not
        // simulated trip duration.  The completion pool has a generous queue
        // cap so it never blocks the response path.
        if (completionPool_) {
            completionPool_->enqueue([ride]() noexcept {
                try {
                    RideStateMachine::transition(ride, RideStatus::IN_PROGRESS);
                    ride->setStartedAt(std::chrono::system_clock::now());
                    ride->setCompletedAt(std::chrono::system_clock::now());
                    RideStateMachine::transition(ride, RideStatus::COMPLETED);
                    if (const auto driver = ride->driver()) {
                        driver->setAvailable(true);
                        driver->setCurrentRide(nullptr);
                    }
                } catch (...) {
                    // State machine may throw if another thread already transitioned
                    // this ride (e.g., a race between two completionPool_ workers for
                    // the same ride_id in a high-load scenario).  Safe to ignore.
                }
            });
        }

        // ── Build JSON response ───────────────────────────────────────────
        std::ostringstream oss;
        oss << std::fixed;
        oss.precision(2);
        oss << '{'
            << "\"status\":\"ok\","
            << "\"ride_id\":\""     << rideId   << "\","
            << "\"driver_id\":\""   << driverId << "\","
            << "\"fare\":"          << fare     << ','
            << "\"surge\":"         << (surge ? "true" : "false") << ','
            << "\"dispatch_ms\":"   << dispatchMs
            << '}';

        res.set_content(oss.str(), "application/json");
    });

    // ── GET /health ───────────────────────────────────────────────────────
    srv_->Get("/health", [this](const httplib::Request&, httplib::Response& res) {
        std::ostringstream oss;
        oss << '{'
            << "\"status\":\"ok\","
            << "\"drivers_seeded\":"  << cfg_.numDrivers      << ','
            << "\"riders_seeded\":"   << cfg_.numRiders       << ','
            << "\"total_requests\":"  << totalRequests()
            << '}';
        res.set_content(oss.str(), "application/json");
    });

    // ── GET /metrics ──────────────────────────────────────────────────────
    srv_->Get("/metrics", [this](const httplib::Request&, httplib::Response& res) {
        const int64_t total   = totalRequests();
        const int64_t success = successfulDispatches();
        const int64_t failed  = failedDispatches();
        const double  sr      = total > 0
                                    ? (static_cast<double>(success) / static_cast<double>(total)) * 100.0
                                    : 0.0;

        std::ostringstream oss;
        oss << std::fixed;
        oss.precision(2);
        oss << '{'
            << "\"total_requests\":"        << total   << ','
            << "\"successful_dispatches\":" << success << ','
            << "\"failed_dispatches\":"     << failed  << ','
            << "\"success_rate_pct\":"      << sr
            << '}';
        res.set_content(oss.str(), "application/json");
    });

    // ── POST /reset ───────────────────────────────────────────────────────
    // Zero all live counters between benchmark runs without restarting the server.
    srv_->Post("/reset", [this](const httplib::Request&, httplib::Response& res) {
        totalRequests_.store(0,    std::memory_order_relaxed);
        successDispatches_.store(0, std::memory_order_relaxed);
        failedDispatches_.store(0,  std::memory_order_relaxed);
        res.set_content(R"({"status":"reset"})", "application/json");
    });

    // ── Global exception handler ──────────────────────────────────────────
    srv_->set_exception_handler(
        [](const httplib::Request&, httplib::Response& res, std::exception_ptr ep) {
            std::string msg = "internal server error";
            try { if (ep) std::rethrow_exception(ep); }
            catch (const std::exception& e) { msg = e.what(); }
            catch (...) {}
            res.status = 500;
            res.set_content(
                "{\"status\":\"error\",\"message\":\"" + msg + "\"}",
                "application/json");
        });
}

// ─── Network I/O ─────────────────────────────────────────────────────────────

void UberHttpServer::listen(const std::string& host, int port) {
    srv_->listen(host, port);
}

void UberHttpServer::stop() {
    if (srv_) srv_->stop();
}

}  // namespace uber
