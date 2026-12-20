// Quarantine of frequencies that keep producing steady non-voice signals (carriers, spurs, data, jamming).
//
// A recording counts as a strike when it is not voice, not "doubtful", not kept and was not made on a
// frequency whose list rule is `voice`, and it is a steady signal (classifier `steady_frac` high or the
// recording ran to the maximum length). Any real voice recording on the frequency clears the strikes.
// After `strikes` in a row the scanner stops opening channels there for `minutes`; the pause doubles
// at every repeat (up to `maxMinutes`). Everything is in memory: a restart starts clean. Nothing is
// written to the lists, and nothing is deleted.
#pragma once

#include "engine/config.h"
#include "engine/freq_registry.h"
#include "engine/recording_store.h"

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

class Quarantine
{
public:
    struct Entry
    {
        double freqHz = 0;
        int strikes = 0;        // in a row, towards the next pause
        int level = 0;          // pauses so far
        int64_t untilMs = 0;    // 0 = not paused now
        int64_t lastMs = 0;
        uint64_t skipped = 0;   // detections swallowed during pauses
    };

    void configure(const Config& c);
    bool enabled() const;
    // Scanner thread: true while the frequency is paused (also counts the skipped detection).
    bool blocked(double freqHz);
    // Store listener.
    void onRecording(const RecordingInfo& r, const FreqRegistry& reg);
    std::vector<Entry> list() const; // entries that are paused now or have strikes
    bool release(double freqHz);     // forget one frequency
    void clear();

    static bool isSteady(const RecordingInfo& r, double maxDurationS);

private:
    static int64_t key(double f) { return (int64_t)(f / 1000.0 + 0.5); }
    Entry* find(int64_t k);
    mutable std::mutex mtx_;
    bool on_ = false;
    int strikes_ = 3, minutes_ = 30, maxMinutes_ = 480;
    double maxDurationS_ = 120;
    std::vector<std::pair<int64_t, Entry>> items_;
};
