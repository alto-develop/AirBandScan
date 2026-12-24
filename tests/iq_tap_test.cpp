// Dataset capture prototype: the raw-IQ listener must never hold up the scan thread, and its cost is measured.
// ninja -C build iq_tap_test && ./build/iq_tap_test
#include "engine/iq_tap.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <thread>

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

static IqBlockPtr makeBlock(int n, uint64_t first)
{
    auto b = std::make_shared<IqBlock>();
    b->firstSample = first;
    b->iq.resize((size_t)n * 2);
    for (int i = 0; i < n; ++i)
    {
        b->iq[2 * i] = 0.3f * std::cos(0.05f * (float)i) + 0.02f * (float)((i * 7919) % 13 - 6) / 6.f;
        b->iq[2 * i + 1] = 0.3f * std::sin(0.05f * (float)i);
    }
    return b;
}

static double nowS()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

int main()
{
    const double fs = 2.4e6;
    const int blk = 16384;
    auto b = makeBlock(blk, 0);

    // 1. Real-time pace: 2.4 MS/s for 5 s. Nothing may be dropped; report the cost.
    {
        IqTap tap(fs, 25000.0, 32000.0);
        const double t0 = nowS();
        const int n = (int)(5.0 * fs / blk);
        for (int i = 0; i < n; ++i)
        {
            tap.offer(b);
            const double due = t0 + (i + 1) * blk / fs;
            const double d = due - nowS();
            if (d > 0) std::this_thread::sleep_for(std::chrono::duration<double>(d));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        auto s = tap.stats();
        std::printf("real time %.1f MS/s -> %.0f Hz: %.1f%% of one core, %llu blocks, %llu dropped, queue max %zu, slowest block %.2f ms\n",
                    fs / 1e6, s.outRateHz, s.busyPct, (unsigned long long)s.blocks, (unsigned long long)s.dropped, s.queueMax, s.maxBlockMs);
        CHECK(s.dropped == 0);
        CHECK(s.blocks == (uint64_t)n);
        CHECK(s.samplesOut > 0 && std::fabs((double)s.samplesOut / (double)s.samplesIn - s.outRateHz / fs) < 0.01);
        CHECK(s.busyPct < 50.0);   // budget: less than half a core at 2.4 MS/s
    }

    // 2. Throughput headroom: the worker alone, no pacing (how many times faster than real time).
    {
        IqTap tap(fs, 25000.0, 32000.0, 1u << 20);
        const int n = 300;
        const double t0 = nowS();
        for (int i = 0; i < n; ++i) tap.offer(b);
        while (tap.stats().blocks < (uint64_t)n) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        const double dt = nowS() - t0, audio = (double)n * blk / fs;
        std::printf("throughput: %.1f s of IQ in %.2f s = %.1fx real time\n", audio, dt, audio / dt);
        CHECK(audio / dt > 2.0);
    }

    // 3. A stuck worker: offer() stays instant, blocks are dropped and counted.
    {
        IqTap tap(fs, 25000.0, 32000.0, 4);
        tap.setTestDelayUs(200000);   // 200 ms per block
        double worst = 0;
        for (int i = 0; i < 200; ++i)
        {
            const double t = nowS();
            tap.offer(b);
            worst = std::max(worst, nowS() - t);
        }
        auto s = tap.stats();
        std::printf("stuck worker: worst offer() %.3f ms, %llu dropped of 200, queue max %zu\n", worst * 1e3, (unsigned long long)s.dropped, s.queueMax);
        CHECK(worst < 0.005);          // never waits for the worker
        CHECK(s.dropped > 150 && s.queueMax <= 4);
    }
    std::printf(failures ? "FAILED\n" : "iq_tap_test PASS\n");
    return failures ? 1 : 0;
}
