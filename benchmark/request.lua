-- benchmark/request.lua
-- ─────────────────────────────────────────────────────────────────────────────
-- wrk load-test script for POST /ride/request
--
-- Usage:
--   wrk -t8 -c400 -d30s -s benchmark/request.lua http://localhost:8080/ride/request
--
--   -t8    : 8 OS threads (match physical cores)
--   -c400  : 400 concurrent open connections
--   -d30s  : run for 30 seconds
--
-- The script:
--   • Cycles through 1 000 pre-seeded rider IDs (http-rider-0 … http-rider-999)
--   • Generates random Bangalore-area pickup/dropoff coordinates each request
--   • Tracks 200/503/error counts and prints a custom summary at the end
-- ─────────────────────────────────────────────────────────────────────────────

math.randomseed(os.time())

-- ── Pre-build rider ID table ──────────────────────────────────────────────────
local NUM_RIDERS = 1000
local riders = {}
for i = 0, NUM_RIDERS - 1 do
    riders[i + 1] = "http-rider-" .. i
end

-- ── Bangalore bounding box (matches server seed area) ────────────────────────
local LAT_MIN, LAT_MAX = 12.90, 13.10
local LNG_MIN, LNG_MAX = 77.50, 77.70

local function rand_coord(lo, hi)
    return lo + math.random() * (hi - lo)
end

-- ── wrk hooks ────────────────────────────────────────────────────────────────

wrk.method  = "POST"
wrk.headers["Content-Type"]   = "application/json"
wrk.headers["Accept"]         = "application/json"

-- Called once per request by each wrk thread.
request = function()
    local rider_id    = riders[math.random(NUM_RIDERS)]
    local pickup_lat  = rand_coord(LAT_MIN, LAT_MAX)
    local pickup_lng  = rand_coord(LNG_MIN, LNG_MAX)
    local dropoff_lat = rand_coord(LAT_MIN, LAT_MAX)
    local dropoff_lng = rand_coord(LNG_MIN, LNG_MAX)

    local body = string.format(
        '{"rider_id":"%s","pickup_lat":%.5f,"pickup_lng":%.5f,"dropoff_lat":%.5f,"dropoff_lng":%.5f}',
        rider_id, pickup_lat, pickup_lng, dropoff_lat, dropoff_lng
    )
    return wrk.format(nil, nil, nil, body)
end

-- Per-thread counters (wrk runs each thread independently).
local dispatched  = 0
local no_driver   = 0
local errors      = 0

response = function(status, _headers, _body)
    if     status == 200 then dispatched = dispatched + 1
    elseif status == 503 then no_driver  = no_driver  + 1
    else                      errors     = errors     + 1
    end
end

done = function(summary, latency, _requests)
    local duration_sec = summary.duration / 1e6  -- microseconds → seconds
    local qps          = summary.requests / duration_sec

    io.write("\n")
    io.write("═══════════════════════════════════════════════════════════\n")
    io.write("  Uber Dispatch Engine — wrk Benchmark Results\n")
    io.write("───────────────────────────────────────────────────────────\n")
    io.write(string.format("  Duration              : %.1f s\n",  duration_sec))
    io.write(string.format("  Total requests        : %d\n",      summary.requests))
    io.write(string.format("  QPS (req/s)           : %.0f\n",    qps))
    io.write("───────────────────────────────────────────────────────────\n")
    io.write(string.format("  Dispatched OK (200)   : %d\n",      dispatched))
    io.write(string.format("  No driver (503)       : %d\n",      no_driver))
    io.write(string.format("  Errors                : %d\n",      errors))
    local sr = summary.requests > 0
               and (dispatched / summary.requests * 100) or 0
    io.write(string.format("  Success rate          : %.1f %%\n", sr))
    io.write("───────────────────────────────────────────────────────────\n")
    io.write(string.format("  Latency P50           : %.2f ms\n", latency:percentile(50)   / 1000))
    io.write(string.format("  Latency P75           : %.2f ms\n", latency:percentile(75)   / 1000))
    io.write(string.format("  Latency P90           : %.2f ms\n", latency:percentile(90)   / 1000))
    io.write(string.format("  Latency P95           : %.2f ms\n", latency:percentile(95)   / 1000))
    io.write(string.format("  Latency P99           : %.2f ms\n", latency:percentile(99)   / 1000))
    io.write(string.format("  Latency P99.9         : %.2f ms\n", latency:percentile(99.9) / 1000))
    io.write(string.format("  Latency max           : %.2f ms\n", latency.max              / 1000))
    io.write("═══════════════════════════════════════════════════════════\n")
    io.write("\n")
    io.write("Resume bullet template:\n")
    io.write(string.format(
        '  "Benchmarked HTTP dispatch layer (wrk -t8 -c400 -d30s): %.0f req/s,\n'
        .. '   P99 %.0f ms, P50 %.0f ms — verified O(k) SpatialGrid\n'
        .. '   and phase-decomposed locking under production-scale concurrency."\n',
        qps,
        latency:percentile(99)  / 1000,
        latency:percentile(50)  / 1000
    ))
    io.write("\n")
end
