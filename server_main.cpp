// server_main.cpp — HTTP server entry point
//
// Wires up the same service graph as main.cpp (simulation) but wraps it
// in UberHttpServer so wrk / k6 / JMeter can hit it over the network.
//
// Usage:
//   ./build/uber_server [host] [port]
//   ./build/uber_server 0.0.0.0 8080   (default)

#include <csignal>
#include <iostream>
#include <memory>
#include <string>

#include "concurrency/ThreadPool.h"
#include "core/services/DispatchSystem.h"
#include "core/services/DriverService.h"
#include "core/services/RiderService.h"
#include "engine/matching/MatchingEngine.h"
#include "engine/pricing/PerKmPricingStrategy.h"
#include "engine/pricing/PricingEngine.h"
#include "engine/pricing/SurgePricingStrategy.h"
#include "http/UberHttpServer.h"

// ── Signal handling ──────────────────────────────────────────────────────────

static uber::UberHttpServer* g_server = nullptr;

static void onSignal(int) {
    std::cout << "\n[uber-server] Shutdown signal received — stopping...\n";
    if (g_server) g_server->stop();
}

// ─────────────────────────────────────────────────────────────────────────────

int main(int argc, char* argv[]) {
    const std::string host = (argc >= 2) ? argv[1] : "0.0.0.0";
    const int         port = (argc >= 3) ? std::stoi(argv[2]) : 8080;

    // ── Service graph (identical wiring to main.cpp simulation) ─────────────
    auto riderService   = std::make_shared<uber::RiderService>();
    auto driverService  = std::make_shared<uber::DriverService>();
    auto matchingEngine = std::make_shared<uber::MatchingEngine>();

    auto baselineStrategy = std::make_shared<uber::PerKmPricingStrategy>(35.0, 11.5);
    auto surgeStrategy    = std::make_shared<uber::SurgePricingStrategy>(35.0);
    auto pricingEngine    = std::make_shared<uber::PricingEngine>(baselineStrategy);

    auto dispatch = std::make_shared<uber::DispatchSystem>(
        riderService, driverService, matchingEngine,
        pricingEngine, baselineStrategy, surgeStrategy);
    dispatch->attachToRiderService();

    // ── Completion pool ───────────────────────────────────────────────────────
    //
    // Handles async ride lifecycle transitions (IN_PROGRESS → COMPLETED) after
    // each HTTP dispatch so drivers are recycled quickly.
    //
    // 16 workers, queue cap 8 000 — large enough that wrk's 400 concurrent
    // connections never saturate it even at peak QPS.
    uber::ThreadPool completionPool(16, 8000);

    // ── Server config ─────────────────────────────────────────────────────────
    uber::UberHttpServer::Config cfg;
    cfg.numDrivers  = 500;   // raise if you see too many 503s
    cfg.numRiders   = 1000;
    cfg.httpThreads = 16;

    uber::UberHttpServer server(dispatch, driverService, riderService,
                                &completionPool, cfg);
    g_server = &server;

    std::signal(SIGINT,  onSignal);
    std::signal(SIGTERM, onSignal);

    std::cout
        << "╔══════════════════════════════════════════════════╗\n"
        << "║          Uber Dispatch Engine — HTTP mode        ║\n"
        << "╚══════════════════════════════════════════════════╝\n"
        << "  Drivers seeded : " << cfg.numDrivers  << "\n"
        << "  Riders seeded  : " << cfg.numRiders   << "\n"
        << "  Listening on   : " << host << ":" << port << "\n"
        << "\n"
        << "  POST /ride/request   — benchmark target\n"
        << "  GET  /health         — liveness probe\n"
        << "  GET  /metrics        — live counters (JSON)\n"
        << "  POST /reset          — zero counters between runs\n"
        << "\n"
        << "  Press Ctrl+C to stop.\n"
        << "──────────────────────────────────────────────────\n";

    server.listen(host, port);  // blocks here

    // ── Shutdown summary ──────────────────────────────────────────────────────
    const int64_t total   = server.totalRequests();
    const int64_t success = server.successfulDispatches();
    const int64_t failed  = server.failedDispatches();
    const double  sr      = total > 0
                                ? (static_cast<double>(success) / static_cast<double>(total)) * 100.0
                                : 0.0;

    std::cout
        << "\n[uber-server] Final stats\n"
        << "  Total requests     : " << total   << "\n"
        << "  Dispatched (200)   : " << success << "\n"
        << "  No driver (503)    : " << failed  << "\n"
        << "  Dispatch success % : " << std::fixed << sr << "%\n";

    return 0;
}
