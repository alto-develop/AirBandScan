// HF through an upconverter: real frequencies 5-7.5 MHz, SDR tuned +125 MHz, USB speech.
#include "engine/scanner.h"
#include "engine/freq_registry.h"
#include "sim_source.h"
#include "util/log.h"

#include <cstdio>
#include <filesystem>
#include <thread>

std::vector<SimSignal> SimSource::signals;
double SimSource::jamFromSec = 0, SimSource::jamFactor = 1;

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

static std::vector<RecordingInfo> run(Config c, FreqRegistry& reg, int seconds, const char* dir)
{
    std::filesystem::remove_all(dir);
    c.recordingsDir = dir;
    RecordingStore store;
    store.setRoot(dir);
    Scanner sc(store, reg);
    std::string err;
    if (!sc.start(c, err)) { std::printf("start failed: %s\n", err.c_str()); ++failures; return {}; }
    std::this_thread::sleep_for(std::chrono::seconds(seconds));
    sc.stop();
    RecordingStore::Query q;
    int total = 0;
    return store.list(q, total);
}

int main()
{
    // Dial 6.000 MHz is heard at 131.000 MHz after the 125 MHz upconverter.
    SimSource::signals = {{131.000e6, 2.0, 16.0, 0.12, 1}};
    Config c;
    c.device = "sim";
    c.sampleRate = 2.4e6;
    c.converterHz = 125e6;
    c.modulation = "usb";
    c.mp3Auto = false;
    c.channelBwHz = 3000;
    std::string err;
    parseRanges("5-7.5", c.ranges, err);
    FreqRegistry reg;
    std::string e;
    reg.setDir("ssbtest_lists");
    std::filesystem::remove_all("ssbtest_lists");
    reg.reload(e);

    c.datasetBench = true;   // the raw-IQ side listener must not change what is recorded
    auto a = run(c, reg, 22, "ssbtest_rec1");
    std::printf("search mode: %zu recordings\n", a.size());
    for (auto& r : a)
        std::printf("  %.4f MHz %d ms voice=%d score=%.2f (%s)\n", r.freqHz / 1e6, r.durationMs, r.voice, r.score, r.reason.c_str());
    CHECK(!a.empty());
    if (!a.empty())
    {
        // Search mode only sees the sideband at the scanner's resolution (2.3 kHz bins):
        // the dial is an estimate and the audio is shifted, so voice is not required here.
        CHECK(std::fabs(a[0].freqHz - 6.0e6) < 2500.0);
    }

    c.datasetBench = false;
    // Lists mode: the dial is known exactly, entry says USB.
    reg.importCsv("hf", "freq_mhz,label,modulation\n6.0,Volmet,usb\n", e);
    reg.setActive("");
    reg.reload(e);
    Config l = c;
    l.scanMode = "lists";
    l.modulation = "am"; // the list entry decides
    auto b = run(l, reg, 22, "ssbtest_rec2");
    std::printf("lists mode: %zu recordings\n", b.size());
    for (auto& r : b)
        std::printf("  %.4f MHz %d ms voice=%d score=%.2f label=%s (%s)\n", r.freqHz / 1e6, r.durationMs, r.voice, r.score, r.label.c_str(), r.reason.c_str());
    CHECK(!b.empty());
    if (!b.empty())
    {
        CHECK(std::fabs(b[0].freqHz - 6.0e6) < 1.0);
        CHECK(b[0].label == "Volmet");
        CHECK(b[0].voice);
    }
    // AM through the converter: real 5.0 MHz heard at 130.0 MHz.
    SimSource::signals = {{130.000e6, 2.0, 10.0, 0.05}};
    Config m = c;
    m.modulation = "am";
    m.channelBwHz = 8000;
    reg.setActive("");
    auto d = run(m, reg, 20, "ssbtest_rec3");
    std::printf("AM via converter: %zu recordings\n", d.size());
    CHECK(!d.empty());
    if (!d.empty())
    {
        std::printf("  %.4f MHz voice=%d score=%.2f\n", d[0].freqHz / 1e6, d[0].voice, d[0].score);
        CHECK(std::fabs(d[0].freqHz - 5.0e6) < 15000.0);
    }
    std::printf(failures ? "FAILED\n" : "ssb_test PASS\n");
    return failures ? 1 : 0;
}
