// Airband scanner engine.
//
// Port of rtl-sdr-scanner-cpp's detection pipeline onto AirScope's
// lightweight SDR/DSP stack (no GNU Radio / SoapySDR / MQTT):
//
//   * configured ranges are split into windows the SDR can see at once and
//     hopped through (dwell time per window, stay while something is live);
//   * every 20 ms a Welch-averaged FFT frame is computed, averaged in time
//     and smoothed in frequency;
//   * each window learns its own noise floor, then keeps adapting it slowly;
//   * a bin rising start_level dB above noise opens a transmission, snapped
//     to the airband channel raster; it stays open while above stop_level
//     and closes after timeout_ms of silence (or max_duration_s);
//   * every open transmission becomes a Channel (AM demod + recorder) which
//     is seeded with a pre-roll from an IQ ring so the first syllable is kept.
#pragma once

#include "dsp/jfft.h"
#include "engine/channel.h"
#include "engine/iq_tap.h"
#include "engine/config.h"
#include "engine/gain_guard.h"
#include "engine/recording_store.h"
#include "sdr/sdr_source.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class FreqRegistry;
class LiveAudioSink;
class DatasetStore;
class Quarantine;

// Lists mode: the centre of a window carries the DC spike and the image of the converter, so it should not sit on a wanted
// frequency. Moves the centre of the group fr[i..j] (window [lo, hi]) by at most the slack of the usable band until no
// frequency of `fr` is closer than `avoidHz`; returns the original centre when that is not possible or avoidHz is 0.
double chooseWindowCenter(const std::vector<double>& fr, double lo, double hi, double usableHz, double avoidHz);

class Scanner
{
public:
    struct Window
    {
        double lo, hi, center;
    };

    struct Live
    {
        int     id;
        double  freqHz;
        int64_t startMs;
        double  relDb;
        float   audio;
    };

    struct Status
    {
        bool running = false;
        std::string error;
        std::string device;
        double fs = 0, centerHz = 0, binHz = 0;
        int windowIdx = 0;
        std::vector<Window> windows;
        std::vector<bool> windowReady;
        std::vector<float> windowNoiseDbfs;  // learned noise floor per window: power in a 25 kHz channel, dBFS (-999 = not learned yet)
        double noiseDbfs = -999;             // median of the learned windows
        std::vector<float> windowJam;   // noise shelf (dB) above the learned floor, per window (anti-jam)
        int gainLevel = 0;              // anti-jam gain guard: steps down now
        std::string gainText;           // what the guard set, e.g. "gain 38.6 -> 32.6 dB"
        double clipRatio = -1;          // share of clipped samples (RTL-SDR), -1 = unknown
        uint64_t overloads = 0;         // front-end / ADC overload events reported by the device (SDRplay)
        double jamDb = 0;               // the same for the window being scanned
        std::vector<Live> live;
        uint64_t drops = 0;
        uint64_t detections = 0;
        double framesPerSec = 0;
        int64_t startedMs = 0;
        // for /api/interference
        std::string sensorId, antenna, filter, site;
        double gainDb = -1, ppm = 0, converterMhz = 0;
        int64_t gainChangedMs = 0;       // last change of the gain by the guard
        int64_t lastOverloadMs = 0;      // last time the overload counter grew
        uint64_t overloadsLastMin = 0;
        int overloadsThreshold = 1;      // events per minute that count as trouble
        // dataset_bench prototype (IqTap)
        bool tapOn = false;
        uint64_t tapBlocks = 0, tapDropped = 0, tapQueueMax = 0;
        double tapBusyPct = 0, tapMaxBlockMs = 0, tapOutHz = 0;
    };

    struct Spectrum
    {
        bool valid = false;
        int windowIdx = 0;
        double lo = 0, hi = 0, centerHz = 0;
        double startLevel = 0, stopLevel = 0;
        std::vector<float> db, noise; // pooled to <= kMaxCols, lo..hi
    };

    struct History
    {
        double lo = 0, hi = 0;
        int cols = 0;
        std::vector<int64_t> timeMs;
        std::vector<uint8_t> cells; // rows * cols, dB = v / 2 - 130
    };

    static constexpr int kMaxCols = 1024;

    Scanner(RecordingStore& store, FreqRegistry& reg) : store_(store), reg_(reg) {}
    void setLiveSink(LiveAudioSink* s) { live_ = s; }
    void setDataset(DatasetStore* d) { dataset_ = d; }
    void setQuarantine(Quarantine* q) { quar_ = q; }
    ~Scanner() { stop(); }

    bool start(const Config& cfg, std::string& err);
    void stop();
    bool running() const { return running_.load(); }

    Status status();
    Spectrum spectrum();
    bool history(int window, History& out);

    // SDR back-end for a device type (nullptr if not in this build).
    static std::unique_ptr<SdrSource> createSource(const std::string& type);
    // address: rtl_tcp server / Pluto URI for the network sources.
    static std::vector<SdrDeviceInfo> listDevices(const std::string& type, const std::string& address = "");
    // Device index to open: cfg.deviceSerial when set, else cfg.deviceIndex.
    // -1 with err filled when the serial is not connected.
    static int resolveDevice(const Config& cfg, SdrSource& src, std::string& err);
    static std::vector<Window> splitWindows(const std::vector<FreqRange>& ranges, double fs);
    // Windows for the configured scan mode. In "lists" mode they are packed
    // around the frequencies of the active lists; err is filled when there
    // is nothing to scan.
    std::vector<Window> planWindows(const Config& cfg, double fs, std::string& err) const;

private:
    struct WinState
    {
        std::vector<float> noise;
        std::vector<double> learnSum;
        int learnFrames = 0;
        bool ready = false;
        // Long-term waterfall (one row per second while dwelling here).
        std::vector<float> histMax;
        int histN = 0;
        // anti-jam: shelf of the noise floor per block of bins (smoothed), and the largest of them
        std::vector<float> comp;
        float jam = 0;
    };

    struct Active
    {
        std::shared_ptr<Channel> ch;
        int bin;
    };

    void onSamples(const float* iq, int n);
    void dspLoop();
    void tune(int w);
    void frame();
    void detect(WinState& W, const std::vector<float>& sm, uint64_t frameEnd);
    void pool(const std::vector<float>& src, std::vector<float>& dst) const;
    bool ignored(double f) const;
    int64_t nowMs() const;

    RecordingStore& store_;
    FreqRegistry& reg_;
    LiveAudioSink* live_ = nullptr;
    Quarantine* quar_ = nullptr;
    // anti-jam gain guard (2b)
    void guardTick();
    void guardApply(int level);
    GainGuard guard_;
    int64_t guardLast_ = 0;
    std::deque<std::pair<int64_t, uint64_t>> ovHist_;
    uint64_t lastOv_ = 0;
    int guardMaxLevel_ = 0, guardLnaSteps_ = 0, guardBaseIfgr_ = 0, guardBaseLna_ = 0;
    bool guardOn_ = false;
    DatasetStore* dataset_ = nullptr;
    Config cfg_;
    std::unique_ptr<IqTap> tap_;   // dataset_bench prototype; null when off
    int64_t tapLogMs_ = 0;
    std::unique_ptr<SdrSource> src_;
    std::thread thread_;
    std::atomic<bool> running_{false};
    std::atomic<bool> quit_{false};

    // SDR thread -> DSP thread
    std::mutex qMtx_;
    std::condition_variable qCv_;
    std::deque<std::shared_ptr<IqBlock>> queue_;
    size_t queuedSamples_ = 0;
    std::atomic<uint64_t> drops_{0};

    // DSP thread state
    double fs_ = 0;
    int N_ = 4096;
    int K_ = 1;  // FFTs per frame
    int T_ = 8;  // frames in the time average
    int g_ = 4;  // grouping half-width in bins
    double binHz_ = 0;
    std::vector<Window> windows_;
    std::vector<WinState> ws_;
    int cur_ = 0;
    double centerHz_ = 0;
    uint64_t sample_ = 0;      // absolute sample counter (end of last block)
    uint64_t frameEnd_ = 0;    // sample index at the end of the current frame
    uint64_t ringHeadSample_ = 0;
    uint64_t skip_ = 0;        // samples to discard after a retune
    uint64_t dwellStart_ = 0;
    JFFT fft_;
    std::vector<double> window_;
    double winNorm_ = 1.0;
    std::vector<JFFT::cpx_type> fftBuf_;
    int fftFill_ = 0;
    std::vector<double> welch_;
    int welchN_ = 0;
    std::deque<std::vector<float>> avgRing_;
    std::vector<double> avgSum_;
    std::vector<float> ring_; // pre-roll IQ (interleaved)
    size_t ringPos_ = 0, ringCount_ = 0;
    std::vector<Active> active_;
    std::vector<std::shared_ptr<Channel>> closing_;
    int nextId_ = 1;
    int iLo_ = 0, iHi_ = 0;

    // Shared with API threads
    mutable std::mutex snapMtx_;
    Status status_;
    Spectrum spec_;
    std::vector<History> hist_;
    uint64_t frames_ = 0;
    int64_t fpsT0_ = 0;
    uint64_t fpsF0_ = 0;
};
