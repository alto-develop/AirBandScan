// Dataset capture (docs/DATASET_SPEC.md): quarantine of decimated IQ clips of reliable non-voice transmissions.
//
// Channels submit candidates; a background thread writes them as SigMF (cf32_le + meta) into
// <dir>/quarantine/ and enforces the TTL and the size quota there. Submitting never blocks: a full queue drops the
// candidate. Nothing here decides what is voice: the caller only submits what passed the privacy gate.
#pragma once

#include <atomic>
#include <complex>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct DatasetCandidate
{
    std::string id;                 // recording id (so a later "It's voice"/delete can purge it) or cap-<ms>-<kHz>
    std::string receiver, sensorId, hardwareProfile, antenna, filter, site;
    std::string modulation, scanMode, rule, classifierReason, digClass, profile;
    int64_t startMs = 0;
    double freqHz = 0, sdrCenterHz = 0, sdrRateHz = 0, gainDb = 0, converterMhz = 0;
    double peakDb = 0, snrDb = 0, jamDb = 0;
    bool declaredNonvoice = false;  // captured because of dataset_nonvoice_ranges, not by the classifier alone
    double iqRateHz = 0;
    // Capture window and the measured shape of this transmission (from the scanner frame that opened it)
    double windowCenterHz = 0, windowWidthHz = 0;
    double bw6Hz = -1, bw15Hz = -1;               // -1 = not measured
    double measuredLowHz = 0, measuredHighHz = 0; // absolute -6 dB edges (0 = not measured)
    double boxMarginHz = 0;                       // technical margin added to the suggested box (one scanner bin)
    bool shapeAtScannerEdge = false;
    std::vector<std::complex<float>> iq;
};

// Occupied band of a clip, measured on the clip itself (averaged power spectrum): the extent of all frequencies that stay at least
// 6 dB above the noise floor. Offsets are relative to the window centre. Needs no signal at the moment the transmission opened.
struct OccupiedBand
{
    bool valid = false;
    std::string reason;            // when not valid: clip_too_short | not_above_noise
    double lowHz = 0, highHz = 0;  // relative to the centre of the capture window
    double peakOverFloorDb = 0;
    bool atEdge = false;           // the extent reaches the usable edge of the window: the real signal may be wider
};
OccupiedBand measureOccupiedBand(const std::vector<std::complex<float>>& iq, double rateHz, double windowWidthHz);

class DatasetStore
{
public:
    struct Stats
    {
        uint64_t written = 0, dropped = 0, purged = 0, expired = 0, failed = 0, skippedLimit = 0;
        uint64_t files = 0, bytes = 0;
        std::string dir;
    };

    DatasetStore();
    ~DatasetStore();
    DatasetStore(const DatasetStore&) = delete;
    DatasetStore& operator=(const DatasetStore&) = delete;

    void configure(const std::string& dir, double quotaMb, int ttlDays);
    bool submit(DatasetCandidate&& c);            // never waits; false when dropped
    int purge(const std::string& id);             // removes the clip of a recording (voice / delete); files removed
    int purgeByFreq(double freqHz, double matchHz); // removes clips near a frequency (rule voice)
    // A person confirmed/rejected the type of the clip: rewrites the annotation fields in its meta. False if no clip.
    bool annotate(const std::string& id, const std::string& type, const std::string& source, const std::string& note, const std::string& state);
    struct ExportResult { int samples = 0, skipped = 0; uint64_t bytes = 0; std::string path, error; };
    // Manual export (stage 5): a ZIP (store, no compression) of the human-CONFIRMED clips with SigMF files, manifest.json/csv.
    // Rejected, unlabeled and stale clips are not exported. Runs in the caller's thread; the scanner is not involved.
    ExportResult exportZip(const std::string& outPath, bool includeUnconfirmedNoise = false);
    void sweep();                                 // TTL + quota now (also runs periodically)
    Stats stats();

    static std::string sha256Hex(const void* data, size_t n);   // exposed for tests

private:
    void run();
    void rebuildIndex();
    bool write(const DatasetCandidate& c);
    std::string qdir() const;

    std::mutex mtx_;
    std::condition_variable cv_;
    std::deque<DatasetCandidate> q_;
    bool quit_ = false;
    std::thread th_;
    std::string dir_;
    double quotaMb_ = 1024;
    int ttlDays_ = 7;
    std::atomic<uint64_t> written_{0}, dropped_{0}, purged_{0}, expired_{0}, failed_{0};
    std::atomic<int> delayMs_{0};
    std::atomic<int> maxPerFreq_{0};          // 0 = no limit
    std::atomic<bool> idxDirty_{true};        // unlabeled clips per channel must be recounted
    std::atomic<uint64_t> skippedLimit_{0};
    std::map<long, int> unlabeledPerKhz_;     // writer thread only
public:
    void setTestDelayMs(int ms) { delayMs_ = ms; }
    // Do not store another clip of a channel (rounded to 1 kHz) while this many UNLABELED clips of it are waiting. 0 = off.
    void setMaxPerFreq(int n) { maxPerFreq_ = n < 0 ? 0 : n; idxDirty_ = true; }
};
