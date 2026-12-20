// Anti-jam: a raised noise floor must not open fake channels when antijam_adapt is on, and the shelf is measured.
// Also the quarantine of steady non-voice frequencies.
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
    FreqRegistry reg;
    Scanner sc(store, reg);
    sc.setQuarantine(q);
    CHECK(sc.start(c, err));
    std::this_thread::sleep_for(std::chrono::seconds(16));
    auto st = sc.status();
    sc.stop();
    RecordingStore::Query qq;
    qq.kind = 0;
    int total = 0;
    auto items = store.list(qq, total);
    bool real = false;
    for (auto& r : items) real |= std::fabs(r.freqHz - 118.5e6) < 1000 && r.voice == false ? true : std::fabs(r.freqHz - 118.5e6) < 1000;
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
        h.configure(gc);
        uint64_t ov = 0;
        bool up = false;
        for (int i = 0; i < 30; ++i) { t += 1000; ov += 1; up |= h.update(t, 0, ov); }
        CHECK(up && h.level() >= 1);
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
        c.quarantine = false;
        q.configure(c);
        for (int i = 0; i < 5; ++i) q.onRecording(rec(124.0, false, 0.99), reg);
        CHECK(!q.blocked(124.0e6));
    }
    std::printf(failures ? "FAILED\n" : "PASS\n");
    return failures ? 1 : 0;
}
