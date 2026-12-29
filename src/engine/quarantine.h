// Quarantine of frequencies that keep producing steady non-voice signals (carriers, spurs, data, jamming).
//
// A recording counts as a strike when it is not voice, not "doubtful", not kept and was not made on a
// frequency whose list rule is `voice`, and it is a steady signal (classifier `steady_frac` high or the
// recording ran to the maximum length). Any real voice recording on the frequency clears the strikes.
// After `strikes` in a row the scanner stops opening channels there for `minutes`; the pause doubles
// at every repeat (up to `maxMinutes`). Everything is in memory: a restart starts clean. Nothing is
// written to the lists, and nothing is deleted.
//
// Optional second mechanism, `ignore_wideband` (off by default): weak steady "ghosts" (spurs, intermod,
// a wideband burst seen on several neighbouring channels at once) hardly ever repeat on the *same*
// frequency, so the strikes above never add up. With it on, the strikes are also counted per
// neighbourhood (+-`wideband_radius_khz`); two ghosts that open together on one receiver count double.
// A neighbourhood pause swallows only weak detections (`wideband_max_peak_db`): a strong call gets through.
// Optional `ignore_skirt` (needs ignore_wideband): paused neighbourhoods whose edges are within `skirt_merge_khz`
// merge into one wide zone (at most +-`skirt_max_khz`), so a spur comb around a strong carrier or an analogue TV
// sound carrier becomes one zone instead of dozens of silenced frequencies. Never across recent voice.
// Voice rules, voice/doubtful/Keep/manual recordings and strong signals (a DMR beacon, say) are never touched.
#pragma once

#include "engine/config.h"
#include "engine/freq_registry.h"
#include "engine/recording_store.h"

#include <cstdint>
#include <functional>
#include <map>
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
        double radiusHz = 0;    // > 0: a neighbourhood (ignore_wideband), freqHz is its centre
        uint64_t skipped = 0;   // detections swallowed during pauses
        int64_t pausedMs = 0;   // start of the current / last pause
        int64_t lastSkipMs = 0; // last detection swallowed (evidence that the interference is still there)
        int64_t changedMs = 0;  // last change of `state`
        int64_t clearedMs = 0;  // pause lifted early because the frequency went quiet (0 = not cleared)
        int64_t decayedMs = 0;  // last time the level / strikes were reduced
        std::vector<int64_t> repeats;   // arrival times of recent non-voice recordings (quarantine_repeat_count)
        std::string state;      // filled by list(): ACTIVE (strikes, no pause yet), PAUSED, CLEARED, WATCH (level > 0, observed), NORMAL
    };

    void configure(const Config& c);
    bool enabled() const;
    // Scanner thread: true while the frequency is paused (also counts the skipped detection).
    // relDb = level of the detection above the noise: neighbourhood pauses only swallow weak ones.
    bool blocked(double freqHz, double relDb = 1e9);
    // Store listener.
    void onRecording(const RecordingInfo& r, const FreqRegistry& reg);
    std::vector<Entry> list() const; // entries that are paused now or have strikes
    bool release(double freqHz);     // forget one frequency
    void clear();
    // Housekeeping, about once a second from a scanner thread: lifts pauses on quiet frequencies and lets the repeat level decay.
    // Does nothing unless quarantine_release_quiet_min / quarantine_level_decay_min are set.
    void tick();
    static void setClockForTest(std::function<int64_t()> f);   // tests: a fake wall clock (empty = real time)
    // Evidence of real traffic (voice, doubtful, Keep, manual): also used to seed it from the stored recordings at start.
    void noteVoice(double freqHz, int64_t whenMs);
    // ignore_wideband: did two ghosts open together on this receiver within the last `withinMs`?
    bool coincidenceRecent(const std::string& rx, int64_t withinMs) const;
    bool widebandEnabled() const { std::lock_guard<std::mutex> lk(mtx_); return wb_; }

    static bool isSteady(const RecordingInfo& r, double maxDurationS);
    // A weak steady recording without speech: the kind `ignore_wideband` counts.
    static bool isGhost(const RecordingInfo& r, double maxDurationS, double maxPeakDb);

private:
    static int64_t key(double f) { return (int64_t)(f / 1000.0 + 0.5); }
    Entry* find(int64_t k);
    bool voiceRecently(double f, double tolHz, int64_t now) const;
    Entry* findZone(double f);
    void maintain(int64_t now);          // mtx_ held
    void maintainOne(Entry& e, int64_t now);
    std::string stateOf(const Entry& e, int64_t now) const;
    static void beginPause(Entry& e, int64_t now);
    void pauseEntry(Entry& e, double freqHz, int64_t now, const char* why);   // mtx_ held
    void zoneStrike(double f, int weight, int64_t now);
    void mergeSkirt(double centre, int64_t now);
    bool voiceInSpan(double lo, double hi, int64_t now) const;
    mutable std::mutex mtx_;
    bool on_ = false, exact_ = false, wb_ = false;
    double wbRadiusHz_ = 25000, wbMaxPeakDb_ = 12;
    bool skirt_ = false;
    double skirtMergeHz_ = 100000, skirtMaxHz_ = 250000;
    struct Seen { int64_t startMs, arrivedMs; std::string rx; double freqHz; bool paired; };
    std::vector<Seen> seen_;       // recent ghosts, to find ones that opened together
    std::vector<Entry> zones_;
    std::map<std::string, int64_t> coinc_;   // receiver -> last time two ghosts opened together
    int voiceGuardH_ = 6;
    std::vector<std::pair<int64_t, int64_t>> voice_;   // (kHz, last voice time)
    int strikes_ = 3, minutes_ = 30, maxMinutes_ = 480, quietMin_ = 0, decayMin_ = 0, clearedTtlMin_ = 10, repeatCount_ = 0, repeatWindowMin_ = 10;
    int64_t lastMaintainMs_ = 0;
    double maxDurationS_ = 120;
    std::vector<std::pair<int64_t, Entry>> items_;
};
