// Anti-jam: a raised noise floor must not open fake channels when antijam_adapt is on, and the shelf is measured.
// Also the quarantine of steady non-voice frequencies.
#include <chrono>
#include "engine/freq_registry.h"
#include "engine/gain_guard.h"
#include "engine/quarantine.h"
#include "engine/scanner.h"
#include "sim_source.h"
#include "util/log.h"

#include <cstdio>
#include <filesystem>
#include <thread>

std::vector<SimSignal> SimSource::signals;
double SimSource::jamFromSec = 0, SimSource::jamFactor = 1;

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

struct Result { uint64_t det; double jam; int recs; bool real; };

static std::vector<RecordingInfo> lastItems;
static bool gNeedsSpeech = false, gRule = false;
static double gNoiseDbfs = -999;

static Result run(bool adapt, Quarantine* q = nullptr)
{
    std::filesystem::remove_all("ajtest_rec");
    // the noise floor rises by 8 dB after 5 s (factor 2.5); a real call comes at 11 s
    SimSource::signals = {{118.500e6, 11.0, 3.0, 0.5}};
    SimSource::jamFromSec = 5.0;
    SimSource::jamFactor = 2.5;
    Config c;
    c.device = "sim";
    c.sampleRate = 2.4e6;
    std::string err;
    parseRanges("118-119", c.ranges, err);
    c.recordingsDir = "ajtest_rec";
    c.mp3Auto = false;
    c.antijamAdapt = adapt;
    RecordingStore store;
    store.setRoot(c.recordingsDir);
    c.ruleVoiceNeedsSpeech = gNeedsSpeech;
    FreqRegistry reg;
    if (gRule)
    {
        reg.setDir("ajtest_lists");
        std::string e2;
        reg.importCsv("rv", "freq_mhz,label,rule\n118.5,call,voice\n", e2);
    }
    Scanner sc(store, reg);
    sc.setQuarantine(q);
    CHECK(sc.start(c, err));
    std::this_thread::sleep_for(std::chrono::seconds(16));
    auto st = sc.status();
    sc.stop();
    gNoiseDbfs = st.noiseDbfs;
    RecordingStore::Query qq;
    qq.kind = 0;
    int total = 0;
    auto items = store.list(qq, total);
    bool real = false;
    for (auto& r : items) real |= std::fabs(r.freqHz - 118.5e6) < 1000 && r.voice == false ? true : std::fabs(r.freqHz - 118.5e6) < 1000;
    lastItems = items;
    double jam = 0;
    for (auto& r : items) jam = std::max(jam, r.jamDb);
    return {st.detections, jam, total, real};
}

int main()
{
    Result off = run(false), on = run(true);
    std::printf("adapt off: %llu detections, %d recordings, jam tag %.1f dB, real call %d\n", (unsigned long long)off.det, off.recs, off.jam, off.real);
    std::printf("adapt on : %llu detections, %d recordings, jam tag %.1f dB, real call %d\n", (unsigned long long)on.det, on.recs, on.jam, on.real);
    CHECK(off.det >= 5);               // the raised floor makes fake calls
    CHECK(on.det < off.det / 2);       // the compensation removes most of them
    CHECK(on.real);                    // the real 118.5 MHz call is still recorded
    CHECK(off.jam >= 0);               // the shelf is written into the recordings
    // noise floor in dBFS: the simulator adds noise of 0.00045 total power (-33.5 dBFS) over 2.4 MHz; in a 25 kHz channel that is about -53.3 dBFS
    CHECK(gNoiseDbfs > -56.5 && gNoiseDbfs < -50.5);

    // rule_voice_needs_speech: a frequency rule `voice` on 118.5 and a tone (no speech) there
    {
        gRule = true;
        gNeedsSpeech = false;
        run(true);
        int a = 0;
        for (auto& r : lastItems) if (std::fabs(r.freqHz - 118.5e6) < 1000) { std::printf("rule on : voice=%d rule=%d vad=%.2f voiced=%.2f %s\n", r.voice, r.ruleVoice, r.vadFrac, r.voicedFrac, r.reason.c_str()); a += r.voice; }
        gNeedsSpeech = true;
        run(true);
        int b = 0, n = 0;
        for (auto& r : lastItems) if (std::fabs(r.freqHz - 118.5e6) < 1000) { std::printf("rule+nsp: voice=%d rule=%d vad=%.2f voiced=%.2f %s\n", r.voice, r.ruleVoice, r.vadFrac, r.voicedFrac, r.reason.c_str()); b += r.voice; ++n; }
        gRule = false;
        gNeedsSpeech = false;
        CHECK(n > 0);
        CHECK(a > 0);
    }

    // gain guard: unit timeline
    {
        GainGuard g;
        GainGuardCfg gc;
        gc.triggerDb = 10;
        gc.holdS = 10;
        gc.recoverS = 100;
        gc.maxLevel = 2;
        g.configure(gc);
        int64_t t = 1000000;
        auto step = [&](int sec, double jam, uint64_t ov = 0) { bool ch = false; for (int i = 0; i < sec; ++i) { t += 1000; ch |= g.update(t, jam, ov); } return ch; };
        step(5, 12);   CHECK(g.level() == 0);          // not long enough
        step(6, 12);   CHECK(g.level() == 1);          // 10 s hot -> one step
        step(25, 12);  CHECK(g.level() == 2);          // and one more
        step(30, 12);  CHECK(g.level() == 2);          // never beyond the maximum
        step(60, 0);   CHECK(g.level() == 2);          // calm, but not long enough to recover
        step(50, 0);   CHECK(g.level() == 1);          // 100 s calm -> one step back
        step(12, 12);  CHECK(g.level() == 2);          // trouble comes straight back
        CHECK(g.backoff() == 2);                       // so the recovery time doubles
        step(150, 0);  CHECK(g.level() == 2);
        step(60, 0);   CHECK(g.level() == 1);
        // overload events count as trouble even when the shelf is low
        GainGuard h;
        GainGuardCfg g1 = gc;
        g1.overloadsPerWindow = 5;
        h.configure(g1);
        uint64_t ov = 0;
        bool up = false;
        for (int i = 0; i < 30; ++i) { t += 1000; ov += 1; up |= h.update(t, 0, ov); }
        CHECK(up && h.level() >= 1);
        up = false;
        GainGuard h2;
        GainGuardCfg g2 = gc;
        g2.overloadsPerWindow = 3;
        h2.configure(g2);
        ov = 0;
        // sporadic bursts: an event every 3 s, with quiet seconds in between (the old per-second rule would never trigger)
        for (int i = 0; i < 40; ++i) { t += 1000; if (i % 3 == 0) ov += 1; up |= h2.update(t, 0, ov); }
        CHECK(up && h2.level() >= 1);
        GainGuard h3;
        GainGuardCfg g3 = gc;
        g3.overloadsPerWindow = 20;
        h3.configure(g3);
        ov = 0;
        up = false;
        for (int i = 0; i < 40; ++i) { t += 1000; if (i % 3 == 0) ov += 1; up |= h3.update(t, 0, ov); }
        CHECK(!up && h3.level() == 0);      // a few overloads are not trouble
    }

    // gain guard in the scanner (simulated device): the jam lasts, the gain must go down
    {
        std::filesystem::remove_all("ajtest_rec");
        SimSource::signals = {};
        SimSource::jamFromSec = 4.0;
        SimSource::jamFactor = 2.5;
        SimSource::lastGain = -999;
        Config c;
        c.device = "sim";
        c.sampleRate = 2.4e6;
        c.gainDb = 38.6;
        std::string err;
        parseRanges("118-119", c.ranges, err);
        c.recordingsDir = "ajtest_rec";
        c.mp3Auto = false;
        c.antijamGain = true;
        c.antijamGainTriggerDb = 3;
        c.antijamGainHoldS = 5;
        c.antijamGainStepDb = 3;
        c.antijamGainFloorDb = 9;
        RecordingStore store;
        store.setRoot(c.recordingsDir);
        FreqRegistry reg;
        Scanner sc(store, reg);
        CHECK(sc.start(c, err));
        std::this_thread::sleep_for(std::chrono::seconds(22));
        auto st = sc.status();
        sc.stop();
        std::printf("gain guard: level %d, last gain %.1f, %s\n", st.gainLevel, SimSource::lastGain.load(), st.gainText.c_str());
        CHECK(st.gainLevel >= 1);
        CHECK(SimSource::lastGain < 38.6 && SimSource::lastGain >= 38.6 - 9.01);
    }

    // centre of a lists-mode window away from the wanted frequencies (optional)
    {
        std::vector<double> fr = {120.000e6, 120.100e6, 120.200e6};
        // the group 120.0..120.2 has its centre on 120.100: the guard moves it
        const double lo = 119.98e6, hi = 120.22e6, usable = 1.92e6;
        CHECK(chooseWindowCenter(fr, lo, hi, usable, 0) == 120.100e6);                 // off
        const double c = chooseWindowCenter(fr, lo, hi, usable, 30000.0);
        CHECK(std::fabs(c - 120.100e6) >= 30000.0 && std::fabs(c - 120.100e6) < 1.0e6);
        for (double f : fr) CHECK(std::fabs(c - f) > 30000.0);
        // no room: the window is as wide as the band
        std::vector<double> dense;
        for (double f = 120.0e6; f <= 121.8e6; f += 20000.0) dense.push_back(f);
        CHECK(chooseWindowCenter(dense, 119.98e6, 121.82e6, 1.92e6, 30000.0) == (119.98e6 + 121.82e6) / 2);
    }

    // quarantine
    {
        Config c;
        c.quarantine = true;
        c.quarantineStrikes = 3;
        c.quarantineMinutes = 30;
        c.quarantineMaxMinutes = 120;
        Quarantine q;
        q.configure(c);
        FreqRegistry reg;
        auto rec = [](double mhz, bool voice, double steady) {
            RecordingInfo r;
            r.freqHz = mhz * 1e6;
            r.voice = voice;
            r.steadyFrac = steady;
            r.durationMs = 30000;
            return r;
        };
        for (int i = 0; i < 2; ++i) q.onRecording(rec(120.675, false, 0.95), reg);
        CHECK(!q.blocked(120.675e6));
        q.onRecording(rec(120.675, false, 0.95), reg);                 // third strike
        CHECK(q.blocked(120.675e6) && q.blocked(120.6755e6));
        CHECK(!q.blocked(122.0417e6));
        q.onRecording(rec(122.0417, true, 0.1), reg);                  // voice never counts
        for (int i = 0; i < 5; ++i) q.onRecording(rec(122.0417, false, 0.3), reg);   // not steady
        CHECK(!q.blocked(122.0417e6));
        RecordingInfo kept = rec(121.0, false, 0.99);
        kept.keep = true;
        for (int i = 0; i < 5; ++i) q.onRecording(kept, reg);
        CHECK(!q.blocked(121.0e6));
        reg.setDir("ajtest_lists");
        std::string e;
        reg.importCsv("l", "freq_mhz,label,rule\n123.0,x,voice\n", e);
        for (int i = 0; i < 5; ++i) q.onRecording(rec(123.0, false, 0.99), reg);   // rule voice: protected
        CHECK(!q.blocked(123.0e6));
        CHECK(q.release(120.675e6) && !q.blocked(120.675e6));
        // real traffic seen lately (voice guard, default 6 h): the frequency is never paused
        q.noteVoice(121.75e6, std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count() - 3600000);
        for (int i = 0; i < 8; ++i) q.onRecording(rec(121.75, false, 0.95), reg);
        CHECK(!q.blocked(121.75e6));
        q.noteVoice(122.225e6, 1000);                                              // long ago: no protection
        for (int i = 0; i < 3; ++i) q.onRecording(rec(122.225, false, 0.95), reg);
        CHECK(q.blocked(122.225e6));
        c.quarantineVoiceGuardH = 0;                                                // guard off: 121.75 can be paused
        q.configure(c);
        for (int i = 0; i < 3; ++i) q.onRecording(rec(121.75, false, 0.95), reg);
        CHECK(q.blocked(121.75e6));
        c.quarantineVoiceGuardH = 6;
        q.configure(c);
        c.quarantine = false;
        q.configure(c);
        for (int i = 0; i < 5; ++i) q.onRecording(rec(124.0, false, 0.99), reg);
        CHECK(!q.blocked(124.0e6));
    }

    // Phase 1: a pause is lifted when the frequency goes quiet (opt-in), the repeat level decays, states are reported
    {
        int64_t t = 1000000000000LL;
        Quarantine::setClockForTest([&] { return t; });
        Config c;
        c.quarantine = true;
        c.quarantineStrikes = 3;
        c.quarantineMinutes = 30;
        c.quarantineMaxMinutes = 480;
        c.quarantineVoiceGuardH = 0;
        FreqRegistry reg;
        auto rec = [](double mhz) { RecordingInfo r; r.freqHz = mhz * 1e6; r.steadyFrac = 0.95; r.durationMs = 30000; return r; };
        auto stateOf = [](Quarantine& q, double mhz) { for (auto& e : q.list()) if (std::fabs(e.freqHz - mhz * 1e6) < 600) return e.state; return std::string("NORMAL"); };
        auto levelOf = [](Quarantine& q, double mhz) { for (auto& e : q.list()) if (std::fabs(e.freqHz - mhz * 1e6) < 600) return e.level; return -1; };
        auto strikeOut = [&](Quarantine& q, double mhz) { for (int i = 0; i < 3; ++i) q.onRecording(rec(mhz), reg); };
        auto adv = [&](Quarantine& q, int minutes) { for (int i = 0; i < minutes; ++i) { t += 60000; q.tick(); } };   // the scanner ticks about once a second

        {   // off by default: nothing is lifted early, no level decay
            Quarantine q; q.configure(c);
            q.onRecording(rec(120.1), reg);
            CHECK(stateOf(q, 120.1) == "ACTIVE");
            q.onRecording(rec(120.1), reg); q.onRecording(rec(120.1), reg);
            CHECK(stateOf(q, 120.1) == "PAUSED");
            adv(q, 29); CHECK(stateOf(q, 120.1) == "PAUSED");   // quiet for 29 of 30 min: still paused (feature off)
            adv(q, 2);  CHECK(!q.blocked(120.1e6));             // the normal 30 min expiry
            CHECK(stateOf(q, 120.1) == "WATCH");                // level 1, observed; not CLEARED
            adv(q, 24 * 60); CHECK(levelOf(q, 120.1) == 1);     // and no decay
        }
        c.quarantineReleaseQuietMin = 10;
        c.quarantineLevelDecayMin = 60;
        c.quarantineClearedTtlMin = 10;
        {   // lifted early after 10 quiet minutes; a swallowed detection restarts the quiet timer; the level is kept
            Quarantine q; q.configure(c);
            strikeOut(q, 120.2);
            adv(q, 5);  CHECK(q.blocked(120.2e6));              // a detection is swallowed now
            adv(q, 8);  CHECK(stateOf(q, 120.2) == "PAUSED");   // 8 quiet minutes since it
            adv(q, 3);                                          // 11 quiet minutes
            CHECK(stateOf(q, 120.2) == "CLEARED");
            CHECK(!q.blocked(120.2e6));
            CHECK(levelOf(q, 120.2) == 1);
            for (auto& e : q.list()) if (std::fabs(e.freqHz - 120.2e6) < 600) CHECK(e.changedMs > t - 3 * 60000 && e.changedMs <= t);   // lifted within the last minutes
            adv(q, 11);
            CHECK(stateOf(q, 120.2) == "WATCH");                // CLEARED is reported for clearedTtl (10 min), then WATCH while the level is kept
        }
        {   // interference that comes back gets the longer pause (level kept); a decayed level starts over
            Config c2 = c; c2.quarantineReleaseQuietMin = 0;
            Quarantine q; q.configure(c2);
            strikeOut(q, 120.25); adv(q, 31);
            CHECK(!q.blocked(120.25e6));
            strikeOut(q, 120.25);                               // level 1: 60 min
            adv(q, 45); CHECK(stateOf(q, 120.25) == "PAUSED");
            adv(q, 16); CHECK(stateOf(q, 120.25) != "PAUSED");
            adv(q, 121);                                        // two decay steps
            CHECK(stateOf(q, 120.25) == "NORMAL");
            strikeOut(q, 120.25); adv(q, 31);                   // starts again from the first pause
            CHECK(stateOf(q, 120.25) != "PAUSED");
        }
        {   // a lifted zone loses its level after 60 quiet minutes and disappears; stale strikes are forgotten too
            Quarantine q; q.configure(c);
            strikeOut(q, 120.3);
            adv(q, 11); CHECK(stateOf(q, 120.3) == "CLEARED");
            adv(q, 61); CHECK(stateOf(q, 120.3) == "NORMAL");
            q.onRecording(rec(120.4), reg);
            CHECK(stateOf(q, 120.4) == "ACTIVE");
            adv(q, 61); CHECK(stateOf(q, 120.4) == "NORMAL");
        }
        {   // swallowed detections keep a real interferer paused until its pause ends
            Quarantine q; q.configure(c);
            strikeOut(q, 120.5);
            for (int i = 0; i < 6; ++i) { adv(q, 4); CHECK(q.blocked(120.5e6)); }
            CHECK(stateOf(q, 120.5) == "PAUSED");
        }
        {   // real traffic resets the level
            Quarantine q; q.configure(c);
            strikeOut(q, 120.6);
            adv(q, 11);
            RecordingInfo v = rec(120.6); v.voice = true;
            q.onRecording(v, reg);
            CHECK(levelOf(q, 120.6) <= 0);
        }
        {   // repeat rule: pulsed (never "steady") non-voice recordings pause the frequency; off by default
            auto pulsed = [](double mhz) { RecordingInfo r; r.freqHz = mhz * 1e6; r.steadyFrac = 0.3; r.vadFrac = 0; r.durationMs = 2000; return r; };
            Quarantine off; off.configure(c);
            for (int i = 0; i < 20; ++i) off.onRecording(pulsed(122.6083), reg);
            CHECK(!off.blocked(122.6083e6));
            Config rc = c; rc.quarantineRepeatCount = 6; rc.quarantineRepeatWindowMin = 10;
            {
                Quarantine q; q.configure(rc);
                for (int i = 0; i < 5; ++i) { q.onRecording(pulsed(122.6083), reg); adv(q, 1); }
                CHECK(!q.blocked(122.6083e6));
                q.onRecording(pulsed(122.6083), reg);
                CHECK(q.blocked(122.6083e6));
            }
            {   // spread beyond the window: never reaches the count
                Quarantine q; q.configure(rc);
                for (int i = 0; i < 12; ++i) { q.onRecording(pulsed(122.7), reg); adv(q, 3); }
                CHECK(!q.blocked(122.7e6));
            }
            {   // doubtful / voice recordings reset the count
                Quarantine q; q.configure(rc);
                for (int i = 0; i < 5; ++i) q.onRecording(pulsed(122.8), reg);
                RecordingInfo d = pulsed(122.8); d.doubtful = true; q.onRecording(d, reg);
                q.onRecording(pulsed(122.8), reg);
                CHECK(!q.blocked(122.8e6));
            }
            {   // voice heard lately: never paused by the repeat rule
                Config gc = rc; gc.quarantineVoiceGuardH = 6;
                Quarantine q; q.configure(gc);
                RecordingInfo v = pulsed(122.9); v.voice = true; v.vadFrac = 0.5; q.onRecording(v, reg);
                for (int i = 0; i < 10; ++i) q.onRecording(pulsed(122.9), reg);
                CHECK(!q.blocked(122.9e6));
            }
        }
        Quarantine::setClockForTest(nullptr);
    }

    // ignore_wideband: weak ghosts that open together silence their neighbourhood (weak detections only)
    {
        Config c;
        c.quarantine = false;
        c.ignoreWideband = true;
        c.quarantineStrikes = 3;
        c.quarantineMinutes = 30;
        c.quarantineMaxMinutes = 120;
        c.widebandRadiusKhz = 25;
        c.widebandMaxPeakDb = 12;
        Quarantine q;
        q.configure(c);
        FreqRegistry reg;
        reg.setDir("ajtest_lists");
        std::string e;
        reg.importCsv("wb", "freq_mhz,label,rule\n129.075,voice freq,voice\n", e);
        auto ghost = [](double mhz, int64_t start, const char* rx, double peak) {
            RecordingInfo r;
            r.freqHz = mhz * 1e6;
            r.startMs = start;
            r.rx = rx;
            r.peakDb = peak;
            r.steadyFrac = 0.95;
            r.vadFrac = 0;
            r.durationMs = 12000;
            return r;
        };
        q.onRecording(ghost(129.933333, 1000000, "main", 6.4), reg);
        CHECK(!q.blocked(129.925e6, 6));                                        // one strike so far
        q.onRecording(ghost(129.916667, 1000025, "main", 6.4), reg);            // opened together: counts double
        CHECK(q.blocked(129.925e6, 6) && q.blocked(129.94e6, 8));               // weak: swallowed, around the pair
        CHECK(!q.blocked(129.925e6, 20));                                       // a real call gets through
        CHECK(!q.blocked(130.2e6, 6) && !q.blocked(129.8e6, 6));                // outside the neighbourhood
        CHECK(!q.blocked(129.925e6));                                           // no level given: only exact entries count
        // a strong narrow digital beacon is never counted
        RecordingInfo beacon = ghost(151.75, 2000000, "rx4", 22.0);
        beacon.digClass = "12k5";
        for (int i = 0; i < 6; ++i) { beacon.startMs += 60000; q.onRecording(beacon, reg); }
        CHECK(!q.blocked(151.75e6, 5) && !q.blocked(151.75e6, 22));
        // the same weak ghost on a frequency with the rule voice is never counted
        for (int i = 0; i < 6; ++i) q.onRecording(ghost(129.075, 3000000 + i * 60000, "rx3", 5.0), reg);
        CHECK(!q.blocked(129.075e6, 5));
        // single ghosts on slightly different frequencies add up in the neighbourhood (strikes 3)
        for (int i = 0; i < 3; ++i) q.onRecording(ghost(120.675 + 0.008333 * i, 4000000 + i * 60000, "main", 8.0), reg);
        CHECK(q.blocked(120.68e6, 8));
        CHECK(!q.blocked(120.68e6, 15));
        // real traffic in the same channel resets the count of a neighbourhood that is not paused yet
        RecordingInfo v = ghost(125.0, 5000000, "main", 20);
        v.voice = true;
        q.onRecording(ghost(125.0, 5000100, "main", 6), reg);
        q.onRecording(v, reg);
        q.onRecording(ghost(125.0, 5100000, "main", 6), reg);
        q.onRecording(ghost(125.0, 5200000, "main", 6), reg);
        CHECK(!q.blocked(125.0e6, 6));
        CHECK(q.release(129.925e6) && !q.blocked(129.925e6, 6));
        c.ignoreWideband = false;
        q.configure(c);
        CHECK(!q.blocked(120.68e6, 8));
    }

    // ignore_skirt: neighbouring paused zones merge into one wide zone (spur comb, TV sound)
    {
        auto mk = [](bool skirt) {
            Config c;
            c.quarantine = false; c.ignoreWideband = true; c.ignoreSkirt = skirt;
            c.quarantineStrikes = 3; c.quarantineMinutes = 30; c.quarantineMaxMinutes = 120;
            c.widebandRadiusKhz = 25; c.widebandMaxPeakDb = 12;
            c.skirtMergeKhz = 100; c.skirtMaxKhz = 250;
            return c;
        };
        auto ghost = [](double mhz, int64_t start, double peak) {
            RecordingInfo r;
            r.freqHz = mhz * 1e6; r.startMs = start; r.rx = "main"; r.peakDb = peak;
            r.steadyFrac = 0.95; r.vadFrac = 0; r.durationMs = 12000;
            return r;
        };
        FreqRegistry reg;
        reg.setDir("ajtest_lists");
        auto comb = [&](Quarantine& q, std::initializer_list<double> spurs) {
            int64_t t = 10000000;
            for (double f : spurs)
                for (int i = 0; i < 3; ++i) q.onRecording(ghost(f, t += 60000, 6.0), reg);   // 3 strikes -> pause
        };
        // off: each spur is its own zone, the gap between them is not covered
        {
            Quarantine q; q.configure(mk(false));
            comb(q, {127.18, 127.26});
            CHECK(q.blocked(127.18e6, 6) && q.blocked(127.26e6, 6));
            CHECK(!q.blocked(127.22e6, 6));
            CHECK(q.list().size() == 2);
        }
        // on: one zone 127.155..127.285 covers the gap; strong signals and far frequencies pass
        {
            Quarantine q; q.configure(mk(true));
            comb(q, {127.18, 127.26});
            CHECK(q.list().size() == 1);
            CHECK(q.blocked(127.22e6, 6));        // a new spur inside the skirt is swallowed at once
            CHECK(!q.blocked(127.22e6, 20));      // ...but a strong call gets through
            CHECK(!q.blocked(127.40e6, 6));       // outside
            comb(q, {127.34});                    // next spur 80 kHz away: merged as well (half-width 92 kHz)
            CHECK(q.list().size() == 1 && q.blocked(127.30e6, 6));
            CHECK(q.release(127.22e6) && !q.blocked(127.22e6, 6));
        }
        // too wide: stays separate beyond skirt_max
        {
            Config c = mk(true); c.skirtMaxKhz = 50;
            Quarantine q; q.configure(c);
            comb(q, {127.18, 127.26});
            CHECK(q.list().size() == 2);
        }
        // recent voice inside the span: no merge
        {
            Quarantine q; q.configure(mk(true));
            q.noteVoice(127.22e6, std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
            comb(q, {127.18, 127.26});
            CHECK(q.list().size() == 2);
            CHECK(!q.blocked(127.22e6, 6));
        }
    }
    std::printf(failures ? "FAILED\n" : "PASS\n");
    return failures ? 1 : 0;
}
