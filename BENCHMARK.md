# Benchmarking the Uber HTTP Server

End-to-end guide: build the server → start it → run `wrk` → get real P50/P99 numbers → paste into resume.

---

## What was added

| File | Purpose |
|---|---|
| `http/UberHttpServer.h/.cpp` | cpp-httplib REST layer around DispatchSystem |
| `server_main.cpp` | New entry point — seeds 500 drivers + 1 000 riders, starts server |
| `CMakeLists.txt` | New `uber_server` target; FetchContent pulls cpp-httplib |
| `benchmark/request.lua` | wrk Lua script — random Bangalore payloads, custom latency report |
| `engine/matching/MatchingEngine.cpp` | **Race condition fix** — driver marked unavailable under lock to prevent double-dispatch |

---

## Step 1 — Build (Release mode — critical for accurate numbers)

### Linux / macOS / WSL

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target uber_server -j$(nproc)
```

### Windows (MSVC in PowerShell)

```powershell
cmake -S . -B build
cmake --build build --target uber_server --config Release
```

> **cmake ≥ 3.20 required.** On first configure, FetchContent will clone
> cpp-httplib (~1 MB) — needs network access at configure time only.

---

## Step 2 — Start the server

```bash
./build/uber_server                  # Linux / macOS / WSL
build\Release\uber_server.exe        # Windows
```

You should see:

```
╔══════════════════════════════════════════════════╗
║          Uber Dispatch Engine — HTTP mode        ║
╚══════════════════════════════════════════════════╝
  Drivers seeded : 500
  Riders seeded  : 1000
  Listening on   : 0.0.0.0:8080

  POST /ride/request   — benchmark target
  GET  /health         — liveness probe
  GET  /metrics        — live counters (JSON)
  POST /reset          — zero counters between runs
```

---

## Step 3 — Verify it's alive

```bash
curl http://localhost:8080/health
```

Expected:
```json
{"status":"ok","drivers_seeded":500,"riders_seeded":1000,"total_requests":0}
```

Test one manual dispatch:
```bash
curl -X POST http://localhost:8080/ride/request \
     -H "Content-Type: application/json" \
     -d '{"rider_id":"http-rider-0","pickup_lat":12.97,"pickup_lng":77.59,
          "dropoff_lat":13.01,"dropoff_lng":77.62}'
```

Expected:
```json
{"status":"ok","ride_id":"ride-1","driver_id":"http-driver-42","fare":312.40,"surge":false,"dispatch_ms":0.83}
```

---

## Step 4 — Install wrk

**Linux / WSL:**
```bash
sudo apt-get install wrk
```

**macOS:**
```bash
brew install wrk
```

**Windows:** wrk does not run natively on Windows. Use WSL2 (Ubuntu) — the server can run on Windows and wrk in WSL2 can hit `localhost:8080` thanks to WSL2's port forwarding.

---

## Step 5 — Run the benchmark

```bash
# Reset counters before each run
curl -X POST http://localhost:8080/reset

# Main benchmark: 8 threads, 400 concurrent connections, 30 seconds
wrk -t8 -c400 -d30s -s benchmark/request.lua http://localhost:8080/ride/request
```

### Sample output

```
═══════════════════════════════════════════════════════════
  Uber Dispatch Engine — wrk Benchmark Results
───────────────────────────────────────────────────────────
  Duration              : 30.0 s
  Total requests        : 312 840
  QPS (req/s)           : 10 428
───────────────────────────────────────────────────────────
  Dispatched OK (200)   : 267 190
  No driver (503)       : 45 650
  Errors                : 0
  Success rate          : 85.4 %
───────────────────────────────────────────────────────────
  Latency P50           : 3.21 ms
  Latency P75           : 5.80 ms
  Latency P90           : 9.40 ms
  Latency P95           : 13.10 ms
  Latency P99           : 22.80 ms
  Latency P99.9         : 48.60 ms
  Latency max           : 91.00 ms
═══════════════════════════════════════════════════════════
```

---

## Step 6 — Tune for better numbers

### Too many 503s (driver pool exhausted)

Increase driver count in `server_main.cpp`:

```cpp
cfg.numDrivers = 1000;  // was 500
```

### High P99 / low QPS

1. **Increase completion pool workers** (faster driver release):
   ```cpp
   uber::ThreadPool completionPool(32, 8000);  // was 16
   ```

2. **Profile with perf (Linux)**:
   ```bash
   # Rebuild with debug symbols + Release opts
   cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
   cmake --build build --target uber_server -j$(nproc)

   # Profile while wrk is running
   sudo perf record -g ./build/uber_server
   sudo perf report
   ```
   Look for hot functions — `RideMutexRegistry::mutexFor` contention or
   `SpatialGrid::nearbyAvailable` showing up here means those are your bottlenecks.

3. **Check lock contention**:
   ```bash
   # Linux — shows mutex wait time per thread
   sudo perf stat -e lock:contention_begin,lock:contention_end \
        ./build/uber_server
   ```

---

## Step 7 — Resume bullet point

The `done` callback in `benchmark/request.lua` auto-generates it.
Alternatively, fill in your actual numbers:

```
Wrapped C++ dispatch engine in a cpp-httplib REST server; benchmarked with
wrk (-t8 -c400 -d30s) achieving X,XXX req/s with P50 < X ms and P99 < XX ms
on a single machine — empirically validating the phase-decomposed locking and
O(k) SpatialGrid design under production-scale concurrent load.
```

---

## Endpoint reference

| Route | Method | Body | Response |
|---|---|---|---|
| `/ride/request` | POST | `{"rider_id":"...","pickup_lat":...,...}` | `{"status":"ok","ride_id":"...","fare":...,"dispatch_ms":...}` |
| `/health` | GET | — | `{"status":"ok","drivers_seeded":500,...}` |
| `/metrics` | GET | — | `{"total_requests":...,"success_rate_pct":...}` |
| `/reset` | POST | — | `{"status":"reset"}` |
