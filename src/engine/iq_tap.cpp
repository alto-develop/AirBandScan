#include "engine/iq_tap.h"

#include "dsp/channelizer.h"

#include <chrono>

namespace
{
int64_t wallNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
} // namespace

IqTap::IqTap(double fs, double bwHz, double outRate, size_t depth)
    : chan_(new Channelizer(fs, 0.0, bwHz, outRate)), depth_(depth ? depth : 1)
{
    outRate_ = chan_->outputRate();
    lastWallNs_ = wallNs();
    th_ = std::thread([this] { run(); });
}

IqTap::~IqTap()
{
    {
        std::lock_guard<std::mutex> lk(mtx_);
        quit_ = true;
    }
    cv_.notify_all();
    if (th_.joinable()) th_.join();
}

void IqTap::offer(const IqBlockPtr& b)
{
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (q_.size() >= depth_)
        {
            ++dropped_;
            return;
        }
        q_.push_back(b);
        if (q_.size() > queueMax_) queueMax_ = q_.size();
    }
    cv_.notify_one();
}

void IqTap::run()
{
    std::vector<std::complex<float>> out;
    for (;;)
    {
        IqBlockPtr b;
        {
            std::unique_lock<std::mutex> lk(mtx_);
            cv_.wait(lk, [&] { return quit_ || !q_.empty(); });
            if (q_.empty()) return;   // quit
            b = std::move(q_.front());
            q_.pop_front();
        }
        const int64_t t0 = wallNs();
        out.clear();
        chan_->process(b->iq.data(), b->count(), out);
        if (int d = delayUs_) std::this_thread::sleep_for(std::chrono::microseconds(d));
        const uint64_t dt = (uint64_t)(wallNs() - t0);
        busyNs_ += dt;
        if (dt > maxBlockNs_) maxBlockNs_ = dt;
        in_ += (uint64_t)b->count();
        out_ += out.size();
        ++blocks_;
    }
}

IqTap::Stats IqTap::stats()
{
    Stats s;
    s.blocks = blocks_;
    s.dropped = dropped_;
    s.samplesIn = in_;
    s.samplesOut = out_;
    s.maxBlockMs = maxBlockNs_ / 1e6;
    s.queueMax = queueMax_;
    s.outRateHz = outRate_;
    const int64_t now = wallNs();
    const uint64_t busy = busyNs_;
    const double wall = (double)(now - lastWallNs_);
    s.busyPct = wall > 0 ? 100.0 * (double)(busy - lastBusyNs_) / wall : 0.0;
    lastWallNs_ = now;
    lastBusyNs_ = busy;
    return s;
}
