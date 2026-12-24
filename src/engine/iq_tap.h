// Prototype of the Dataset Capture listener (docs/DATASET_SPEC.md): a side consumer of the scanner's raw IQ blocks.
//
// It takes a reference to a block the scanner already shares with the active channels (no copy on the scan
// thread), puts it on a small bounded queue and a background thread decimates it to the capture profile rate.
// It writes nothing: it only measures what the decimation costs. Off by default (`dataset_bench`).
//
// The scan thread never waits for it: when the queue is full the block is dropped and counted.
#pragma once

#include "engine/channel.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>

class Channelizer;

class IqTap
{
public:
    struct Stats
    {
        uint64_t blocks = 0;        // blocks decimated
        uint64_t dropped = 0;       // blocks skipped because the queue was full
        uint64_t samplesIn = 0;
        uint64_t samplesOut = 0;
        double busyPct = 0;         // share of wall time the worker was busy since the previous stats() call
        double maxBlockMs = 0;      // slowest block
        size_t queueMax = 0;        // deepest queue seen
        double outRateHz = 0;
    };

    // fs: SDR rate; outRate/bw: the capture profile (e.g. 25 kHz window decimated to ~32 kHz)
    IqTap(double fs, double bwHz, double outRate, size_t depth = 8);
    ~IqTap();
    IqTap(const IqTap&) = delete;
    IqTap& operator=(const IqTap&) = delete;

    void offer(const IqBlockPtr& b);   // scan thread: only a short lock, never waits for the worker
    Stats stats();
    void setTestDelayUs(int us) { delayUs_ = us; }   // tests: a slow worker

private:
    void run();
    std::unique_ptr<Channelizer> chan_;
    size_t depth_;
    std::mutex mtx_;
    std::condition_variable cv_;
    std::deque<IqBlockPtr> q_;
    bool quit_ = false;
    std::thread th_;
    std::atomic<int> delayUs_{0};
    // counters (worker writes, stats() reads)
    std::atomic<uint64_t> blocks_{0}, dropped_{0}, in_{0}, out_{0}, busyNs_{0}, maxBlockNs_{0};
    std::atomic<size_t> queueMax_{0};
    double outRate_ = 0;
    int64_t lastWallNs_ = 0;
    uint64_t lastBusyNs_ = 0;
};
