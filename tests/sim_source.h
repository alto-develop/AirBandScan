// Test-only SDR: white noise plus AM carriers at fixed absolute frequencies,
// honouring setCenterFreq() so the scanner's range hopping can be exercised.
#pragma once

#include "sdr/sdr_source.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <complex>
#include <thread>
#include <vector>

struct SimSignal { double freqHz, startSec, durSec, amp; int ssb = 0; /* 1 = USB speech-like, freqHz is the dial; 2 = plain unmodulated carrier */ };

class SimSource : public SdrSource
{
public:
    static std::vector<SimSignal> signals;
    static double jamFromSec, jamFactor; // from this time the noise amplitude is multiplied by jamFactor (a strong neighbour lifts the floor)

    std::vector<SdrDeviceInfo> listDevices() override { return {{0, "sim", "0"}}; }
    void setCenterFreq(double hz) override { center_ = hz; }
    void setSampleRate(double hz) override { fs_ = hz; }
    inline static std::atomic<double> lastGain{-999};   // what the scanner asked for last
    void setGain(double g) override { lastGain = g; }
    void setBiasTee(bool) override {}
    void setPpm(double) override {}
    double centerFreq() const override { return center_; }
    double sampleRate() const override { return fs_; }
    bool running() const override { return run_; }
    void stop() override { run_ = false; if (th_.joinable()) th_.join(); }
    ~SimSource() override { stop(); }

    bool start(int, SdrSampleCb cb, std::string&) override
    {
        run_ = true;
        th_ = std::thread([this, cb] {
            const int B = 16384;
            std::vector<float> buf(2 * B);
            uint64_t n = 0, rng = 88172645463325252ull;
            auto uni = [&] { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (rng >> 11) * (1.0 / 9007199254740992.0); };
            auto t0 = std::chrono::steady_clock::now();
            while (run_)
            {
                double c = center_.load();
                for (int i = 0; i < B; ++i)
                {
                    double t = (double)(n + i) / fs_;
                    const double na = (jamFactor > 1 && t >= jamFromSec) ? 0.03 * jamFactor : 0.03;
                    double re = (uni() + uni() + uni() - 1.5) * na, im = (uni() + uni() + uni() - 1.5) * na;
                    for (auto& s : signals)
                    {
                        if (t < s.startSec || t > s.startSec + s.durSec || std::fabs(s.freqHz - c) > fs_ * 0.45) continue;
                        if (s.ssb == 1)
                        {
                            // USB: voiced harmonics above the dial, 3.5 Hz syllables, no carrier.
                            double& ph = ssbPhase_[&s - signals.data()];
                            ph += 2 * M_PI * (140 + 30 * std::sin(2 * M_PI * 0.7 * t)) / fs_;
                            const double f0 = 140 + 30 * std::sin(2 * M_PI * 0.7 * t);
                            double env = std::max(0.0, std::sin(2 * M_PI * 3.5 * t));
                            double sr = 0, si = 0;
                            for (int h = 1; h <= 20; ++h)
                            {
                                if (h * f0 < 320 || h * f0 > 2700) continue;
                                double a = 1.0 / (h * h * 0.1 + 1);
                                sr += a * std::cos(h * ph); si += a * std::sin(h * ph);
                            }
                            double rot = 2 * M_PI * (s.freqHz - c) * t;
                            double cr = std::cos(rot), ci = std::sin(rot);
                            re += s.amp * (0.3 + 0.7 * env) * (sr * cr - si * ci);
                            im += s.amp * (0.3 + 0.7 * env) * (sr * ci + si * cr);
                            continue;
                        }
                        double m = s.ssb == 2 ? 1.0 : 1.0 + 0.6 * std::sin(2 * M_PI * 400 * t) * (std::sin(2 * M_PI * 3 * t) > 0 ? 1 : 0);
                        double ph = 2 * M_PI * (s.freqHz - c) * t;
                        re += s.amp * m * std::cos(ph);
                        im += s.amp * m * std::sin(ph);
                    }
                    buf[2 * i] = (float)re;
                    buf[2 * i + 1] = (float)im;
                }
                n += B;
                cb(buf.data(), B);
                std::this_thread::sleep_until(t0 + std::chrono::duration<double>((double)n / fs_));
            }
        });
        return true;
    }

private:
    double ssbPhase_[16] = {};
    std::atomic<double> center_{120e6};
    double fs_ = 2.4e6;
    std::atomic<bool> run_{false};
    std::thread th_;
};
