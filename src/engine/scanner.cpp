#include "engine/scanner.h"
#include "dsp/modulation.h"
#include "engine/digital.h"
#include "engine/freq_registry.h"
#include "engine/quarantine.h"

#include "sdr/rtl_sdr_source.h"
#include "sdr/rtl_tcp_source.h"
#include "sdr/wav_file_source.h"
#if defined(HAS_AIRSPY)
#include "sdr/airspy_source.h"
#endif
#if defined(HAS_AIRSPYHF)
#include "sdr/airspyhf_source.h"
#endif
#if defined(HAS_PLUTO)
#include "sdr/pluto_source.h"
#endif
#if defined(HAS_SDRPLAY)
#include "sdr/sdrplay_source.h"
#endif
#if defined(HAS_HACKRF)
#include "sdr/hackrf_source.h"
#endif
#include "util/log.h"
#if defined(AIRBANDSCAN_SIM)
#include "sim_source.h"
#endif

#include <algorithm>
#include <chrono>
#include <cmath>

namespace {

constexpr double kFrameSec = 0.020;     // detection frame (rtl-sdr-scanner: 50 fps)
constexpr double kTimeAvgSec = 0.160;   // time averaging (GROUPING_Y)
constexpr double kUsable = 0.80;        // usable share of the sample rate
constexpr size_t kMaxHistRows = 3600;
constexpr double kMaxQueueSec = 1.0;

std::unique_ptr<SdrSource> makeSource(const std::string& type)
{
    if (type == "wav") return std::make_unique<WavFileSource>();
#if defined(AIRBANDSCAN_SIM)
    if (type == "sim") return std::make_unique<SimSource>();
#endif
#if defined(HAS_AIRSPY)
    if (type == "airspy") return std::make_unique<AirspySource>();
#endif
#if defined(HAS_AIRSPYHF)
    if (type == "airspyhf") return std::make_unique<AirspyHfSource>();
#endif
#if defined(HAS_PLUTO)
    if (type == "pluto") return std::make_unique<PlutoSource>();
#endif
#if defined(HAS_SDRPLAY)
    if (type == "sdrplay") return std::make_unique<SdrplaySource>();
#endif
#if defined(HAS_HACKRF)
    if (type == "hackrf") return std::make_unique<HackRfSource>();
#endif
    if (type == "rtlsdr") return std::make_unique<RtlSdrSource>();
    if (type == "rtltcp") return std::make_unique<RtlTcpSource>();
    return nullptr;
}

uint8_t dbToCell(float db)
{
    return (uint8_t)std::clamp((int)std::lround((db + 130.0f) * 2.0f), 0, 255);
}

} // namespace

int64_t Scanner::nowMs() const
{
    return (int64_t)std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch()).count();
}

std::unique_ptr<SdrSource> Scanner::createSource(const std::string& type)
{
    return makeSource(type);
}

int Scanner::resolveDevice(const Config& cfg, SdrSource& src, std::string& err)
{
    // Network and file sources have no USB serial.
    if (cfg.deviceSerial.empty() || cfg.device == "rtltcp" || cfg.device == "pluto" || cfg.device == "wav")
        return cfg.deviceIndex;
    int index = findDeviceBySerial(src.listDevices(), cfg.deviceSerial);
    if (index < 0)
        err = "no " + cfg.device + " device with serial '" + cfg.deviceSerial + "'" +
              (cfg.receiverName != "main" || cfg.device != "rtlsdr"
                   ? " (this receiver uses device = " + cfg.device + "; add a line 'device = rtlsdr' or 'device = sdrplay' to its settings if it is a different type)"
                   : "");
    return index;
}

std::vector<SdrDeviceInfo> Scanner::listDevices(const std::string& type, const std::string& address)
{
    auto s = makeSource(type);
    if (!s) return {};
    if (type == "rtltcp")
        s->setAddress(address);
    return s->listDevices();
}

std::vector<Scanner::Window> Scanner::splitWindows(const std::vector<FreqRange>& ranges, double fs)
{
    std::vector<Window> out;
    double usable = fs * kUsable;
    for (auto& r : ranges)
    {
        double w = r.hi - r.lo;
        int n = std::max(1, (int)std::ceil(w / usable - 1e-9));
        double step = w / n;
        for (int i = 0; i < n; ++i)
        {
            double lo = r.lo + i * step, hi = lo + step;
            out.push_back({lo, hi, (lo + hi) * 0.5});
        }
    }
    return out;
}

double chooseWindowCenter(const std::vector<double>& fr, double lo, double hi, double usableHz, double avoidHz)
{
    const double mid = (lo + hi) * 0.5;
    if (avoidHz <= 0) return mid;
    auto clear = [&](double c)
    {
        auto it = std::lower_bound(fr.begin(), fr.end(), c - avoidHz);
        return it == fr.end() || *it > c + avoidHz;
    };
    if (clear(mid)) return mid;
    const double slack = usableHz * 0.5 - (hi - lo) * 0.5;   // how far the centre may move and still cover [lo, hi]
    for (double s = 5000.0; s <= slack; s += 5000.0)
        for (double sign : {1.0, -1.0})
            if (clear(mid + sign * s)) return mid + sign * s;
    return mid;
}

std::vector<Scanner::Window> Scanner::planWindows(const Config& cfg, double fs, std::string& err) const
{
    if (cfg.scanMode != "lists") return splitWindows(cfg.ranges, fs);

    // The lists of THIS receiver (`active_lists` may be set per receiver), not only the global ones.
    std::vector<double> fr;
    size_t outside = 0;
    for (auto& e : reg_.entries(cfg.activeLists))
    {
        if (e.rule == "ignore") continue;
        bool in = false;
        for (auto& r : cfg.ranges) in = in || r.contains(e.freqHz);
        if (cfg.listsInRanges && !in) { ++outside; continue; }
        fr.push_back(e.freqHz);
    }
    if (outside) logWrite("[scan] lists: %zu frequencies outside the ranges are skipped (lists_in_ranges = 1)", outside);
    std::sort(fr.begin(), fr.end());
    fr.erase(std::unique(fr.begin(), fr.end()), fr.end());
    if (fr.empty())
    {
        err = cfg.listsInRanges ? "scan_mode=lists: no frequencies of the active lists inside the ranges" : "scan_mode=lists: no frequencies in the active lists";
        return {};
    }
    // Greedy packing: one window per group that fits in the usable band.
    const double margin = 20000.0, usable = fs * kUsable;
    std::vector<Window> out;
    size_t i = 0;
    while (i < fr.size())
    {
        size_t j = i;
        while (j + 1 < fr.size() && fr[j + 1] - fr[i] + 2 * margin <= usable) ++j;
        double lo = fr[i] - margin, hi = fr[j] + margin;
        out.push_back({lo, hi, chooseWindowCenter(fr, lo, hi, usable, cfg.centerAvoidKhz * 1000.0)});
        i = j + 1;
    }
    return out;
}

bool Scanner::ignored(double f) const
{
    for (auto& r : cfg_.ignored)
        if (r.contains(f)) return true;
    return false;
}

bool Scanner::start(const Config& cfg, std::string& err)
{
    stop();
    cfg_ = cfg;
    src_ = makeSource(cfg.device);
    if (!src_)
    {
        err = "device type '" + cfg.device + "' is not supported by this build";
        std::lock_guard<std::mutex> lk(snapMtx_);
        status_ = Status{};
        status_.error = err;
        return false;
    }
    if (auto* w = dynamic_cast<WavFileSource*>(src_.get()))
    {
        w->setPath(cfg.wavPath);
        w->setLoop(true);
        w->setCenterFreq(cfg.wavCenterHz);
    }
    else
    {
        src_->setAddress(cfg.device == "rtltcp" ? cfg.rtlTcpAddress : cfg.plutoUri);
        src_->setSampleRate(cfg.sampleRate);
        src_->setGain(cfg.gainDb);
        src_->setGainStages(cfg.sdrplayIfgr, cfg.sdrplayLna);
        guardOn_ = false;
        if (cfg.antijamGain)
        {
            const bool sp = cfg.device == "sdrplay";
            if (!sp && cfg.gainDb < 0) logWrite("[antijam] gain guard needs a fixed gain_db (AGC is on); off");
            else if (sp && cfg.gainDb < 0 && cfg.sdrplayIfgr < 0 && cfg.sdrplayLna < 0) logWrite("[antijam] gain guard needs a fixed gain (AGC is on); off");
            else
            {
                guardBaseLna_ = cfg.sdrplayLna >= 0 ? cfg.sdrplayLna : 0;
                guardBaseIfgr_ = cfg.sdrplayIfgr >= 0 ? cfg.sdrplayIfgr : std::clamp((int)std::lround(59.0 - cfg.gainDb), 20, 59);
                guardLnaSteps_ = sp ? std::max(0, cfg.antijamLnaMax - guardBaseLna_) : 0;
                const int gainSteps = std::max(1, (int)std::lround(cfg.antijamGainFloorDb / cfg.antijamGainStepDb));
                guardMaxLevel_ = guardLnaSteps_ + gainSteps;
                GainGuardCfg gc;
                gc.triggerDb = cfg.antijamGainTriggerDb;
                gc.holdS = cfg.antijamGainHoldS;
                gc.overloadsPerWindow = cfg.antijamGainOverloads;
                gc.recoverS = cfg.antijamGainRecoverS;
                gc.maxLevel = guardMaxLevel_;
                guard_.reset();
                guard_.configure(gc);
                guardOn_ = true;
                logWrite("[antijam] gain guard on: up to %d steps (%d of them LNA)", guardMaxLevel_, guardLnaSteps_);
            }
        }
        src_->setPpm(cfg.ppm);
        src_->setBiasTee(cfg.biasTee);
        std::string planErr;
        std::vector<Window> wins = planWindows(cfg, cfg.sampleRate, planErr);
        if (wins.empty() && !planErr.empty())
        {
            logWrite("[scan] start failed: %s", planErr.c_str());
            err = planErr;
            src_.reset();
            std::lock_guard<std::mutex> lk(snapMtx_);
            status_ = Status{};
            status_.error = err;
            return false;
        }
        src_->setCenterFreq((wins.empty() ? 120e6 : wins.front().center) + cfg.converterHz);
    }

    {
        std::lock_guard<std::mutex> lk(qMtx_);
        queue_.clear();
        queuedSamples_ = 0;
    }
    drops_ = 0;
    quit_ = false;
    const int index = resolveDevice(cfg, *src_, err);
    if (index < 0 || !src_->start(index, [this](const float* iq, int n) { onSamples(iq, n); }, err))
    {
        logWrite("[scan] start failed: %s", err.c_str());
        src_.reset();
        std::lock_guard<std::mutex> lk(snapMtx_);
        status_ = Status{};
        status_.error = err;
        return false;
    }

    fs_ = src_->sampleRate();
    if (cfg.device == "wav")
    {
        // A recording can't be retuned: scan the configured ranges that fall
        // inside the file's bandwidth, or the whole file if none do.
        double c = cfg.wavCenterHz, half = fs_ * kUsable / 2;
        std::vector<FreqRange> clipped;
        for (auto& r : cfg.ranges)
        {
            double lo = std::max(r.lo, c - half), hi = std::min(r.hi, c + half);
            if (hi > lo) clipped.push_back({lo, hi});
        }
        if (clipped.empty()) clipped.push_back({c - half, c + half});
        double lo = clipped.front().lo, hi = clipped.front().hi;
        for (auto& r : clipped) { lo = std::min(lo, r.lo); hi = std::max(hi, r.hi); }
        windows_ = {{lo, hi, c}};
    }
    else
    {
        windows_ = planWindows(cfg, fs_, err);
        if (windows_.empty())
        {
            logWrite("[scan] start failed: %s", err.c_str());
            src_->stop();
            src_.reset();
            std::lock_guard<std::mutex> lk(snapMtx_);
            status_ = Status{};
            status_.error = err;
            return false;
        }
    }

    // FFT sized for <= ~1 kHz bins (rtl-sdr-scanner uses a fixed max step).
    N_ = 1024;
    while (N_ < 16384 && fs_ / N_ > 1000.0) N_ *= 2;
    binHz_ = fs_ / N_;
    K_ = std::max(1, (int)std::lround(fs_ * kFrameSec / N_));
    T_ = std::max(2, (int)std::lround(kTimeAvgSec / (K_ * N_ / fs_)));
    g_ = std::max(2, (int)std::ceil(cfg.channelBwHz * 0.5 / binHz_));
    int n = N_;
    fft_.init(n);
    window_.resize(N_);
    double sw = 0;
    for (int i = 0; i < N_; ++i)
    {
        double x = 2.0 * M_PI * i / (N_ - 1);
        window_[i] = 0.42 - 0.5 * std::cos(x) + 0.08 * std::cos(2.0 * x);
        sw += window_[i];
    }
    winNorm_ = 1.0 / (sw * sw); // full-scale tone -> 0 dB
    fftBuf_.assign(N_, 0);
    welch_.assign(N_, 0.0);
    avgSum_.assign(N_, 0.0);
    avgRing_.clear();
    fftFill_ = welchN_ = 0;
    ws_.assign(windows_.size(), WinState{});
    tap_.reset();
    if (cfg.datasetBench) tap_ = std::make_unique<IqTap>(fs_, 25000.0, 32000.0);   // VHF_25K draft profile
    ring_.assign((size_t)(fs_ * (cfg.prerollMs / 1000.0 + 0.1)) * 2 + 2, 0.f);
    ringPos_ = ringCount_ = 0;
    active_.clear();
    closing_.clear();
    sample_ = 0;
    frames_ = 0;

    {
        std::lock_guard<std::mutex> lk(snapMtx_);
        status_ = Status{};
        status_.running = true;
        status_.device = cfg.device;
        status_.fs = fs_;
        status_.binHz = binHz_;
        status_.windows = windows_;
        status_.windowReady.assign(windows_.size(), false);
        status_.windowJam.assign(windows_.size(), 0.f);
        status_.windowNoiseDbfs.assign(windows_.size(), -999.f);
        status_.startedMs = nowMs();
        {
            std::string id = cfg.sensorId;
            if (id.empty())
            {
                id = "abs_";
                for (char ch : cfg.receiverName) id += ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) ? ch : (ch >= 'A' && ch <= 'Z') ? (char)(ch + 32) : '_';
            }
            status_.sensorId = id;
        }
        status_.antenna = cfg.antenna;
        status_.filter = cfg.filter;
        status_.site = cfg.site;
        status_.gainDb = cfg.gainDb;
        status_.ppm = cfg.ppm;
        status_.converterMhz = cfg.converterHz / 1e6;
        status_.overloadsThreshold = cfg.antijamGainOverloads > 0 ? cfg.antijamGainOverloads : 1;
        ovHist_.clear();
        lastOv_ = 0;
        spec_ = Spectrum{};
        hist_.assign(windows_.size(), History{});
    }

    logWrite("[scan] %s @ %.3f MS/s, FFT %d (%.0f Hz bins), %d FFT/frame, %d window(s)",
             cfg.device.c_str(), fs_ / 1e6, N_, binHz_, K_, (int)windows_.size());
    for (size_t i = 0; i < windows_.size(); ++i)
        logWrite("[scan]   window %d: %.4f - %.4f MHz", (int)i, windows_[i].lo / 1e6, windows_[i].hi / 1e6);

    tune(0); // also computes the detection bin range (WAV: centre is fixed)
    running_ = true;
    fpsT0_ = nowMs();
    fpsF0_ = 0;
    thread_ = std::thread([this] { dspLoop(); });
    return true;
}

void Scanner::stop()
{
    quit_ = true;
    qCv_.notify_all();
    if (thread_.joinable()) thread_.join();
    tap_.reset();
    if (src_)
    {
        src_->stop();
        src_.reset();
    }
    // Close anything still recording so it is written out.
    for (auto& a : active_) a.ch->close(false);
    for (auto& a : active_) closing_.push_back(a.ch);
    active_.clear();
    closing_.clear(); // ~Channel joins the worker after it finished writing
    running_ = false;
    std::lock_guard<std::mutex> lk(snapMtx_);
    status_.running = false;
    status_.tapOn = false;
    status_.live.clear();
}

void Scanner::onSamples(const float* iq, int n)
{
    auto b = std::make_shared<IqBlock>();
    b->iq.assign(iq, iq + 2 * n);
    {
        std::lock_guard<std::mutex> lk(qMtx_);
        if (queuedSamples_ > (size_t)(fs_ > 0 ? fs_ * kMaxQueueSec : 4e6))
        {
            drops_++;
            return;
        }
        queuedSamples_ += (size_t)n;
        queue_.push_back(std::move(b));
    }
    qCv_.notify_one();
}

void Scanner::tune(int w)
{
    cur_ = w;
    centerHz_ = windows_[w].center;
    src_->setCenterFreq(centerHz_ + cfg_.converterHz);
    {
        // Samples already queued belong to the old frequency.
        std::lock_guard<std::mutex> lk(qMtx_);
        queue_.clear();
        queuedSamples_ = 0;
    }
    skip_ = (uint64_t)(fs_ * src_->retuneSettleSec());
    fftFill_ = welchN_ = 0;
    std::fill(welch_.begin(), welch_.end(), 0.0);
    avgRing_.clear();
    std::fill(avgSum_.begin(), avgSum_.end(), 0.0);
    ringCount_ = 0;
    dwellStart_ = sample_ + skip_;

    // Bins inside this window (and inside the usable part of the spectrum).
    double half = fs_ * kUsable / 2;
    double lo = std::max(windows_[w].lo, centerHz_ - half);
    double hi = std::min(windows_[w].hi, centerHz_ + half);
    iLo_ = std::clamp((int)std::floor((lo - centerHz_) / binHz_) + N_ / 2, 0, N_ - 1);
    iHi_ = std::clamp((int)std::ceil((hi - centerHz_) / binHz_) + N_ / 2, 0, N_ - 1);
}

void Scanner::dspLoop()
{
    while (!quit_)
    {
        std::shared_ptr<IqBlock> b;
        {
            std::unique_lock<std::mutex> lk(qMtx_);
            qCv_.wait_for(lk, std::chrono::milliseconds(100), [&] { return quit_ || !queue_.empty(); });
            if (quit_) break;
            if (queue_.empty())
            {
                if (src_ && !src_->running())
                {
                    std::lock_guard<std::mutex> sl(snapMtx_);
                    if (status_.error.empty()) status_.error = "SDR stopped delivering samples";
                }
                continue;
            }
            b = std::move(queue_.front());
            queue_.pop_front();
            queuedSamples_ -= (size_t)b->count();
        }

        int n = b->count();
        int off = 0;
        if (skip_ > 0)
        {
            uint64_t s = std::min<uint64_t>(skip_, (uint64_t)n);
            skip_ -= s;
            sample_ += s;
            off = (int)s;
            if (off >= n) continue;
            b->iq.erase(b->iq.begin(), b->iq.begin() + 2 * off);
            n -= off;
        }
        b->firstSample = sample_;
        sample_ += (uint64_t)n; // block end

        // Pre-roll ring.
        const size_t cap = ring_.size() / 2;
        for (int i = 0; i < n; ++i)
        {
            ring_[2 * ringPos_] = b->iq[2 * i];
            ring_[2 * ringPos_ + 1] = b->iq[2 * i + 1];
            ringPos_ = (ringPos_ + 1) % cap;
        }
        ringCount_ = std::min(cap, ringCount_ + (size_t)n);
        ringHeadSample_ = sample_;

        IqBlockPtr shared = b;
        if (tap_) tap_->offer(shared);   // side listener: never waits
        for (auto& a : active_) a.ch->push(shared);

        // Welch FFT accumulation; a frame every K_ FFTs.
        for (int i = 0; i < n; ++i)
        {
            fftBuf_[fftFill_] = JFFT::cpx_type(b->iq[2 * i] * window_[fftFill_],
                                               b->iq[2 * i + 1] * window_[fftFill_]);
            if (++fftFill_ < N_) continue;
            fftFill_ = 0;
            fft_.fft(fftBuf_.data(), N_, JFFT::FORWARD);
            for (int k = 0; k < N_; ++k) welch_[k] += std::norm(fftBuf_[k]);
            if (++welchN_ >= K_)
            {
                frameEnd_ = b->firstSample + (uint64_t)i + 1;
                frame();
                welchN_ = 0;
                std::fill(welch_.begin(), welch_.end(), 0.0);
                if (skip_ > 0) break; // frame() retuned: rest of block is stale
            }
        }

        // Reap channels that finished writing.
        closing_.erase(std::remove_if(closing_.begin(), closing_.end(),
                                      [](const std::shared_ptr<Channel>& c) { return c->finished(); }),
                       closing_.end());
    }
}

void Scanner::pool(const std::vector<float>& src, std::vector<float>& dst) const
{
    int count = iHi_ - iLo_ + 1;
    int f = std::max(1, (count + kMaxCols - 1) / kMaxCols);
    int cols = (count + f - 1) / f;
    dst.assign(cols, -200.f);
    for (int i = 0; i < count; ++i)
        dst[i / f] = std::max(dst[i / f], src[iLo_ + i]);
}

void Scanner::frame()
{
    ++frames_;
    // Power spectrum in dB, fft-shifted.
    std::vector<float> db(N_);
    const double scale = winNorm_ / K_;
    for (int i = 0; i < N_; ++i)
        db[i] = (float)(10.0 * std::log10(welch_[(i + N_ / 2) % N_] * scale + 1e-20));
    // The DC blocker leaves a hole at the centre bin: patch with a neighbour.
    for (int k = -1; k <= 1; ++k) db[N_ / 2 + k] = db[N_ / 2 - 3];

    // Time average over T_ frames.
    avgRing_.push_back(db);
    for (int i = 0; i < N_; ++i) avgSum_[i] += db[i];
    if ((int)avgRing_.size() > T_)
    {
        const auto& old = avgRing_.front();
        for (int i = 0; i < N_; ++i) avgSum_[i] -= old[i];
        avgRing_.pop_front();
    }
    if ((int)avgRing_.size() < T_) return;

    // Light frequency smoothing (3 bins).
    std::vector<float> sm(N_);
    for (int i = 0; i < N_; ++i)
    {
        int a = std::max(0, i - 1), b = std::min(N_ - 1, i + 1);
        double s = 0;
        for (int k = a; k <= b; ++k) s += avgSum_[k];
        sm[i] = (float)(s / ((b - a + 1) * (double)T_));
    }

    WinState& W = ws_[cur_];
    const uint64_t frameEnd = frameEnd_;
    if (!W.ready)
    {
        if (W.learnSum.empty()) W.learnSum.assign(N_, 0.0);
        for (int i = 0; i < N_; ++i) W.learnSum[i] += sm[i];
        W.learnFrames++;
        double learned = W.learnFrames * K_ * N_ / fs_;
        if (learned * 1000.0 >= cfg_.noiseLearnMs)
        {
            W.noise.resize(N_);
            for (int i = 0; i < N_; ++i) W.noise[i] = (float)(W.learnSum[i] / W.learnFrames);
            W.learnSum.clear();
            W.ready = true;
            logWrite("[scan] noise learned for %.3f-%.3f MHz", windows_[cur_].lo / 1e6, windows_[cur_].hi / 1e6);
            // Absolute noise floor: median bin of the scanned range -> power per Hz (window ENBW) -> a 25 kHz channel, in dBFS.
            // Gain dependent on purpose: compare one receiver with the antenna on and with a 50 ohm load, or before/after a change.
            double chanDbfs = -999;
            if (iHi_ > iLo_)
            {
                std::vector<float> v(W.noise.begin() + iLo_, W.noise.begin() + iHi_ + 1);
                std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
                double sw = 0, sw2 = 0;
                for (double w : window_) { sw += w; sw2 += w * w; }
                const double enbwBins = N_ * sw2 / (sw * sw);
                chanDbfs = v[v.size() / 2] - 10.0 * std::log10(enbwBins * binHz_) + 10.0 * std::log10(25000.0);
            }
            std::lock_guard<std::mutex> lk(snapMtx_);
            status_.windowReady[cur_] = true;
            if (cur_ < (int)status_.windowNoiseDbfs.size()) status_.windowNoiseDbfs[cur_] = (float)chanDbfs;
            std::vector<float> ok;
            for (float x : status_.windowNoiseDbfs) if (x > -900.f) ok.push_back(x);
            if (!ok.empty()) { std::nth_element(ok.begin(), ok.begin() + ok.size() / 2, ok.end()); status_.noiseDbfs = ok[ok.size() / 2]; }
        }
    }
    else
        detect(W, sm, frameEnd);

    // Long-term waterfall: max-hold, one row per second of listening on this
    // window (accumulated across hops, so short dwells still produce rows).
    if (W.histMax.empty()) { W.histMax.assign(N_, -200.f); W.histN = 0; }
    for (int i = iLo_; i <= iHi_; ++i) W.histMax[i] = std::max(W.histMax[i], sm[i]);
    W.histN++;
    bool rowDue = W.histN * (double)K_ * N_ / fs_ >= 1.0;

    // Publish snapshots for the web API.
    {
        std::lock_guard<std::mutex> lk(snapMtx_);
        spec_.valid = true;
        spec_.windowIdx = cur_;
        spec_.lo = centerHz_ + (iLo_ - N_ / 2) * binHz_;
        spec_.hi = centerHz_ + (iHi_ - N_ / 2) * binHz_;
        spec_.centerHz = centerHz_;
        spec_.startLevel = cfg_.startLevelDb;
        spec_.stopLevel = cfg_.stopLevelDb;
        pool(sm, spec_.db);
        if (W.ready) pool(W.noise, spec_.noise);
        else spec_.noise.clear();

        if (rowDue)
        {
            std::vector<float> pooled;
            pool(W.histMax, pooled);
            History& H = hist_[cur_];
            H.lo = spec_.lo;
            H.hi = spec_.hi;
            if (H.cols != (int)pooled.size()) { H.cols = (int)pooled.size(); H.cells.clear(); H.timeMs.clear(); }
            H.timeMs.push_back(nowMs());
            for (float v : pooled) H.cells.push_back(dbToCell(v));
            if (H.timeMs.size() > kMaxHistRows)
            {
                H.timeMs.erase(H.timeMs.begin());
                H.cells.erase(H.cells.begin(), H.cells.begin() + H.cols);
            }
        }

        status_.centerHz = centerHz_;
        status_.windowIdx = cur_;
        status_.drops = drops_.load();
        status_.live.clear();
        for (auto& a : active_)
            status_.live.push_back({a.ch->id(), a.ch->freqHz(), a.ch->startMs(), a.ch->relDb(), a.ch->audioLevel()});
        int64_t t = nowMs();
        if (t - fpsT0_ >= 2000)
        {
            status_.framesPerSec = (frames_ - fpsF0_) * 1000.0 / (t - fpsT0_);
            fpsT0_ = t;
            fpsF0_ = frames_;
        }
    }
    if (rowDue)
    {
        std::fill(W.histMax.begin(), W.histMax.end(), -200.f);
        W.histN = 0;
    }

    // Hop to the next window when idle and the dwell time is over.
    if (windows_.size() > 1 && W.ready && active_.empty() &&
        frameEnd > dwellStart_ && (double)(frameEnd - dwellStart_) * 1000.0 / fs_ >= cfg_.dwellMs)
    {
        tune((cur_ + 1) % (int)windows_.size());
    }
}

void Scanner::detect(WinState& W, const std::vector<float>& sm, uint64_t frameEnd)
{
    std::vector<float> rel(N_);
    for (int i = 0; i < N_; ++i) rel[i] = sm[i] - W.noise[i];

    // ---- Anti-jam: how far has the noise floor risen above the learned one? ----
    // The median of the level above the learned floor over a block of bins (~100 kHz, much wider than a
    // channel) is the "shelf" that a strong neighbour lifts; real signals are too narrow to move it.
    // With antijam_adapt the shelf is subtracted from the detection level, so it makes no fake calls.
    {
        const int B = std::max(32, (int)std::lround(100000.0 / binHz_));
        const int span = iHi_ - iLo_ + 1;
        const int nb = std::max(1, span / B);   // the last block takes the remainder
        if ((int)W.comp.size() != nb) W.comp.assign(nb, 0.f);
        std::vector<float> tmp;
        float worst = 0;
        for (int b = 0; b < nb; ++b)
        {
            const int lo = iLo_ + b * B, hi = b == nb - 1 ? iHi_ + 1 : lo + B;
            tmp.assign(rel.begin() + lo, rel.begin() + hi);
            std::nth_element(tmp.begin(), tmp.begin() + tmp.size() / 2, tmp.end());
            const float raw = std::max(0.f, tmp[tmp.size() / 2] - 0.5f);
            W.comp[b] += (raw > W.comp[b] ? 0.3f : 0.03f) * (raw - W.comp[b]);
            worst = std::max(worst, W.comp[b]);
            if (cfg_.antijamAdapt && W.comp[b] > 0.f)
            {
                const float c = (float)std::min<double>(W.comp[b], cfg_.antijamMaxDb);
                for (int i = lo; i < hi; ++i) rel[i] -= c;
            }
        }
        W.jam = worst;
        std::lock_guard<std::mutex> lk(snapMtx_);
        status_.jamDb = worst;
        if (cur_ < (int)status_.windowJam.size()) status_.windowJam[cur_] = worst;
    }
    guardTick();

    auto peakAround = [&](int c, int& at) {
        float best = -1e9f;
        for (int k = std::max(iLo_, c - g_); k <= std::min(iHi_, c + g_); ++k)
            if (rel[k] > best) { best = rel[k]; at = k; }
        return best;
    };

    // ---- Update open transmissions ----
    const uint64_t timeout = (uint64_t)(cfg_.timeoutMs / 1000.0 * fs_);
    const uint64_t maxLen = (uint64_t)(cfg_.maxDurationS * fs_);
    for (size_t j = 0; j < active_.size();)
    {
        Active& a = active_[j];
        int at = a.bin;
        float lvl = peakAround(a.bin, at);
        if (lvl >= cfg_.stopLevelDb) a.ch->noteActive(frameEnd, lvl, sm[at]);
        bool silent = frameEnd - a.ch->lastActiveSample() > timeout;
        bool tooLong = frameEnd - a.ch->firstSample() > maxLen;
        if (silent || tooLong)
        {
            a.ch->close(tooLong && !silent);
            closing_.push_back(a.ch);
            active_.erase(active_.begin() + (long)j);
            continue;
        }
        ++j;
    }

    // ---- Look for new transmissions ----
    std::vector<int> cand;
    for (int i = iLo_; i <= iHi_; ++i)
        if (rel[i] >= cfg_.startLevelDb) cand.push_back(i);
    std::sort(cand.begin(), cand.end(), [&](int a, int b) { return rel[a] > rel[b]; });

    auto nearActive = [&](int bin) {
        for (auto& a : active_)
            if (std::abs(a.bin - bin) <= g_) return true;
        return false;
    };

    for (int i : cand)
    {
        if (nearActive(i)) continue;
        // Climb to the local maximum so the edge of a wide signal can't open
        // a second channel next to the real carrier.
        int p = i;
        for (int it = 0; it < 8; ++it)
        {
            int q = p;
            peakAround(p, q);
            if (q == p) break;
            p = q;
        }
        if (nearActive(p)) continue;

        // Power-weighted centroid over +-1 bin, then snap to the channel raster.
        double sw = 0, sf = 0;
        for (int k = std::max(0, p - 1); k <= std::min(N_ - 1, p + 1); ++k)
        {
            double w = std::pow(10.0, rel[k] / 10.0);
            sw += w;
            sf += w * k;
        }
        double idx = sw > 0 ? sf / sw : p;
        double f = centerHz_ + (idx - N_ / 2) * binHz_;
        // SSB is not on the airband raster: snap to 100 Hz (the dial is worked out below).
        const double snap = modulation::isSsb(modulation::resolve(cfg_.modulation, f)) ? 100.0 : cfg_.channelStepHz;
        if (snap > 0) f = std::round(f / snap) * snap;
        if (f < windows_[cur_].lo || f > windows_[cur_].hi || ignored(f)) continue;
        if (quar_)
        {
            FreqEntry qf;   // a frequency with the rule `voice` is never silenced
            if (!(reg_.find(f, qf, cfg_.activeLists) && qf.rule == "voice") && quar_->blocked(f, rel[p])) continue;
        }
        {
            FreqEntry fe;
            const bool hit = reg_.find(f, fe, cfg_.activeLists);
            if (hit && fe.rule == "ignore") continue;
            if (cfg_.scanMode == "lists")
            {
                if (!hit) continue;
                f = fe.freqHz; // record on the listed frequency
            }
            else if (cfg_.scanMode == "new" && hit)
                continue;
            // SSB: the peak is the middle of the sideband, a channel is named by its dial frequency.
            std::string mod = cfg_.modulation;
            if (hit && !fe.modulation.empty()) mod = fe.modulation;
            mod = modulation::resolve(mod, f);
            if (modulation::isSsb(mod))
            {
                if (hit) f = fe.freqHz;
                else f = std::round((f - modulation::shiftHz(mod)) / 100.0) * 100.0;
            }
        }

        bool dup = false;
        for (auto& a : active_)
        {
            double df = std::fabs(a.ch->freqHz() - f);
            // Same channel, or splatter from a much stronger neighbour.
            if (df < std::max(2000.0, cfg_.channelStepHz * 0.5) ||
                (df < 13000.0 && rel[p] < a.ch->relDb() - 15.0))
                dup = true;
        }
        if (dup) continue;

        // Seed with the pre-roll so the start of the call is not lost.
        size_t pre = std::min(ringCount_, (size_t)(fs_ * cfg_.prerollMs / 1000.0));
        const size_t cap = ring_.size() / 2;
        auto blk = std::make_shared<IqBlock>();
        blk->iq.resize(pre * 2);
        size_t startPos = (ringPos_ + cap - pre) % cap;
        for (size_t k = 0; k < pre; ++k)
        {
            size_t r = (startPos + k) % cap;
            blk->iq[2 * k] = ring_[2 * r];
            blk->iq[2 * k + 1] = ring_[2 * r + 1];
        }
        // The ring always reaches the end of the current block.
        blk->firstSample = ringHeadSample_ - pre;
        int64_t startMs = nowMs() - (int64_t)((ringHeadSample_ - blk->firstSample) * 1000.0 / fs_);

        auto ch = std::make_shared<Channel>(nextId_++, cfg_, store_, fs_, centerHz_, f,
                                            blk->firstSample, startMs, &reg_, live_, dataset_);
        {
            SpectralShape sh = measureShape(rel, p, iLo_, iHi_, binHz_);
            ch->setShape(sh.bw6Hz, sh.bw15Hz);
            if (sh.loBin6 >= 0)   // absolute edges of the measured -6 dB region (bin k is centred on centerHz_ + (k - N/2) * binHz)
                ch->setBox(centerHz_ + (sh.loBin6 - N_ / 2 - 0.5) * binHz_, centerHz_ + (sh.hiBin6 - N_ / 2 + 0.5) * binHz_, binHz_, sh.atEdge6);
            ch->setJam(W.jam);
        }
        ch->push(blk);
        ch->noteActive(frameEnd, rel[p], sm[p]);
        active_.push_back({ch, (int)std::lround((f - centerHz_) / binHz_) + N_ / 2});
        {
            std::lock_guard<std::mutex> lk(snapMtx_);
            status_.detections++;
        }
        logWrite("[scan] start %.4f MHz (+%.1f dB)", f / 1e6, rel[p]);
    }

    // ---- Adapt the noise floor away from open transmissions ----
    for (int i = iLo_; i <= iHi_; ++i)
    {
        bool busy = false;
        for (auto& a : active_)
            if (std::abs(a.bin - i) <= g_ + 2) { busy = true; break; }
        if (busy || rel[i] >= cfg_.startLevelDb) continue;
        float alpha = rel[i] < 0 ? 0.02f : 0.002f;
        W.noise[i] += alpha * (sm[i] - W.noise[i]);
    }
}

// ---- Anti-jam gain guard ----
// RTL-SDR and the like: every level takes `antijam_gain_step_db` off gain_db. SDRplay: the first levels raise the LNA state (the stage
// that fights front-end overload) up to antijam_lna_max, the rest raise the IF reduction.
void Scanner::guardApply(int level)
{
    if (!src_) return;
    std::string text;
    char b[160];
    if (cfg_.device == "sdrplay")
    {
        const int lna = std::min(guardBaseLna_ + std::min(level, guardLnaSteps_), guardBaseLna_ + guardLnaSteps_);
        const int ifgr = std::min(59, guardBaseIfgr_ + (int)std::lround(std::max(0, level - guardLnaSteps_) * cfg_.antijamGainStepDb));
        src_->setGainStages(ifgr, lna);
        std::snprintf(b, sizeof b, "LNA state %d, IF reduction %d dB (set: %d, %d)", lna, ifgr, guardBaseLna_, guardBaseIfgr_);
    }
    else
    {
        const double g = cfg_.gainDb - level * cfg_.antijamGainStepDb;
        src_->setGain(g);
        std::snprintf(b, sizeof b, "gain %.1f dB (set: %.1f)", g, cfg_.gainDb);
    }
    text = level ? b : "";
    logWrite("[antijam] gain guard level %d: %s", level, level ? b : "back to the configured gain");
    std::lock_guard<std::mutex> lk(snapMtx_);
    status_.gainLevel = level;
    status_.gainText = text;
    status_.gainChangedMs = nowMs();
}

void Scanner::guardTick()
{
    if (!src_) return;
    const int64_t now = nowMs();
    if (now - guardLast_ < 1000) return;
    guardLast_ = now;
    if (quar_) quar_->tick();   // lifts pauses on quiet frequencies (opt-in; a no-op while quarantine_release_quiet_min / level_decay_min are 0)
    if (tap_)
    {
        const IqTap::Stats t = tap_->stats();
        {
            std::lock_guard<std::mutex> lk(snapMtx_);
            status_.tapOn = true;
            status_.tapBlocks = t.blocks; status_.tapDropped = t.dropped; status_.tapQueueMax = t.queueMax;
            status_.tapBusyPct = t.busyPct; status_.tapMaxBlockMs = t.maxBlockMs; status_.tapOutHz = t.outRateHz;
        }
        if (now - tapLogMs_ >= 60000)
        {
            tapLogMs_ = now;
            logWrite("[dataset-bench] %.1f%% of one core, %llu blocks, %llu dropped, queue max %zu, slowest block %.1f ms (%.0f -> %.0f Hz)",
                     t.busyPct, (unsigned long long)t.blocks, (unsigned long long)t.dropped, t.queueMax, t.maxBlockMs, fs_, t.outRateHz);
        }
    }
    {   // overload bookkeeping (also reported without the guard)
        const uint64_t ov = src_->overloads();
        std::lock_guard<std::mutex> lk(snapMtx_);
        ovHist_.push_back({now, ov});
        while (ovHist_.size() > 1 && now - ovHist_.front().first > 60000) ovHist_.pop_front();
        status_.overloadsLastMin = ov - ovHist_.front().second;
        if (ov > lastOv_) status_.lastOverloadMs = now;
        lastOv_ = ov;
    }
    if (!guardOn_) return;
    double jam = 0;
    {
        std::lock_guard<std::mutex> lk(snapMtx_);
        for (float v : status_.windowJam) jam = std::max<double>(jam, v);
    }
    if (guard_.update(now, jam, src_ ? src_->overloads() : 0)) guardApply(guard_.level());
}

Scanner::Status Scanner::status()
{
    std::lock_guard<std::mutex> lk(snapMtx_);
    Status s = status_;
    if (src_) { s.overloads = src_->overloads(); s.clipRatio = src_->clipRatio(); }
    s.running = running_.load() && s.error.empty();
    return s;
}

Scanner::Spectrum Scanner::spectrum()
{
    std::lock_guard<std::mutex> lk(snapMtx_);
    return spec_;
}

bool Scanner::history(int window, History& out)
{
    std::lock_guard<std::mutex> lk(snapMtx_);
    if (window < 0 || window >= (int)hist_.size()) return false;
    out = hist_[window];
    return true;
}
