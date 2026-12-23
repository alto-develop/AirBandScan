// Range-hopping integration test: three windows, one transmission in each,
// all of which must be found and recorded while the scanner hops.
#include "engine/scanner.h"
#include "engine/freq_registry.h"
#include "sim_source.h"
#include "util/log.h"

#include <cstdio>
#include <filesystem>
#include <set>
#include <thread>

std::vector<SimSignal> SimSource::signals;
double SimSource::jamFromSec = 0, SimSource::jamFactor = 1;

static int shapeMissing = 0;

int main()
{
    std::filesystem::remove_all("hoptest_rec");
    // One tuner hears one window at a time, so transmissions are staggered.
    SimSource::signals = {{118.500e6, 7.0, 3.0, 0.05}, {120.100e6, 12.0, 3.0, 0.05}, {121.700e6, 17.0, 3.0, 0.05},
                          {120.600e6, 21.5, 0.2, 0.05} /* too short: discarded */};
    Config c;
    c.device = "sim";
    c.sampleRate = 2.4e6;
    std::string err;
    parseRanges("118-123.5", c.ranges, err);
    c.recordingsDir = "hoptest_rec";
    c.mp3Auto = false;
    RecordingStore store;
    store.setRoot(c.recordingsDir);
    FreqRegistry reg;
    Scanner sc(store, reg);
    if (!sc.start(c, err)) { std::printf("start failed: %s\n", err.c_str()); return 1; }
    for (int i = 0; i < 25; ++i)
    {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        auto st = sc.status();
        std::printf("t=%2d window %d/%zu live %zu det %llu hist0 ", i + 1, st.windowIdx, st.windows.size(), st.live.size(),
                    (unsigned long long)st.detections);
        Scanner::History h;
        sc.history(0, h);
        std::printf("%zu rows\n", h.timeMs.size());
    }
    sc.stop();
    RecordingStore::Query q;
    q.kind = 0;
    int total = 0;
    auto items = store.list(q, total);
    int ok = 0;
    for (double f : {118.500e6, 120.100e6, 121.700e6})
        for (auto& r : items)
            if (std::fabs(r.freqHz - f) < 1000)
            {
                ++ok;
                std::printf("found %.4f MHz %d ms, width -6 dB %.1f kHz, class '%s'\n", r.freqHz / 1e6, r.durationMs, r.bw6Hz / 1000.0, r.digClass.c_str());
                if (r.bw6Hz < 0) { std::printf("FAIL: signal width was not recorded\n"); ++shapeMissing; }
                break;
            }
    std::printf("%d/3 transmissions recorded, %d total -> %s\n", ok, total, ok == 3 && total == 3 ? "PASS" : "FAIL");
    int rc = (ok == 3 && total == 3) ? 0 : 1;

    // Scan modes: the same three transmissions, with 120.1 MHz in a list.
    std::filesystem::remove_all("hoptest_lists");
    reg.setDir("hoptest_lists");
    std::string lerr;
    reg.importCsv("mine", "freq_mhz,label,modulation,bandwidth_hz,rule\n120.1,Test,,,auto\n", lerr);
    if (!lerr.empty()) std::printf("import: %s\n", lerr.c_str());
    reg.setActive("");
    reg.reload(lerr);
    for (const char* mode : {"lists", "new"})
    {
        std::filesystem::remove_all("hoptest_rec2");
        Config m = c;
        m.recordingsDir = "hoptest_rec2";
        m.scanMode = mode;
        RecordingStore st2;
        st2.setRoot(m.recordingsDir);
        Scanner s2(st2, reg);
        if (!s2.start(m, err)) { std::printf("%s start failed: %s\n", mode, err.c_str()); return 1; }
        std::this_thread::sleep_for(std::chrono::seconds(25));
        s2.stop();
        RecordingStore::Query q2;
        int t2 = 0;
        auto it2 = st2.list(q2, t2);
        bool a = false, b = false, d = false, lblBad = false;
        for (auto& r : it2)
        {
            if (std::fabs(r.freqHz - 118.5e6) < 1000) a = true;
            if (std::fabs(r.freqHz - 120.1e6) < 1000) { b = true; if (r.label != "Test") lblBad = true; }
            if (std::fabs(r.freqHz - 121.7e6) < 1000) d = true;
        }
        const bool good = !lblBad && (std::string(mode) == "lists" ? (!a && b && !d) : (a && !b && d));
        std::printf("mode %s: 118.5=%d 120.1=%d 121.7=%d -> %s\n", mode, a, b, d, good ? "PASS" : "FAIL");
        if (!good) rc = 1;
    }
    // Lists mode with `active_lists` of the receiver: another list that the global setting would include is not scanned.
    {
        std::string ierr;
        reg.importCsv("other", "freq_mhz,label,modulation,bandwidth_hz,rule\n118.5,Elsewhere,,,auto\n", ierr);
        reg.setActive("");
        reg.reload(ierr);
        std::filesystem::remove_all("hoptest_rec2");
        Config m = c;
        m.recordingsDir = "hoptest_rec2";
        m.scanMode = "lists";
        m.activeLists = "mine";
        RecordingStore st2;
        st2.setRoot(m.recordingsDir);
        Scanner s2(st2, reg);
        if (!s2.start(m, err)) { std::printf("per-receiver lists start failed: %s\n", err.c_str()); return 1; }
        std::this_thread::sleep_for(std::chrono::seconds(25));
        s2.stop();
        RecordingStore::Query q2;
        int t2 = 0;
        bool a = false, b = false;
        for (auto& r : st2.list(q2, t2))
        {
            if (std::fabs(r.freqHz - 118.5e6) < 1000) a = true;
            if (std::fabs(r.freqHz - 120.1e6) < 1000) b = true;
        }
        const bool good = !a && b;
        std::printf("per-receiver active_lists: 118.5=%d 120.1=%d -> %s\n", a, b, good ? "PASS" : "FAIL");
        if (!good) rc = 1;
    }
    // Lists mode with nothing listed must refuse to start.
    {
        FreqRegistry empty;
        empty.setDir("hoptest_lists_empty");
        std::string e2;
        empty.reload(e2);
        RecordingStore st3;
        st3.setRoot("hoptest_rec3");
        Scanner s3(st3, empty);
        Config m = c;
        m.scanMode = "lists";
        m.recordingsDir = "hoptest_rec3";
        const bool refused = !s3.start(m, e2);
        std::printf("empty lists refused: %s (%s)\n", refused ? "PASS" : "FAIL", e2.c_str());
        if (!refused) { s3.stop(); rc = 1; }
    }
    // Two receivers in one process hearing the same transmissions: every call is
    // recorded once per receiver, with distinct ids and the receiver name.
    {
        std::filesystem::remove_all("hoptest_rec4");
        RecordingStore st4;
        st4.setRoot("hoptest_rec4");
        FreqRegistry none;
        Scanner sa(st4, none), sb(st4, none);
        Config ca = c, cb = c;
        ca.recordingsDir = cb.recordingsDir = "hoptest_rec4";
        ca.receiverName = "a";
        cb.receiverName = "b";
        if (!sa.start(ca, err) || !sb.start(cb, err)) { std::printf("two receivers: start failed: %s\n", err.c_str()); return 1; }
        std::this_thread::sleep_for(std::chrono::seconds(25));
        sa.stop();
        sb.stop();
        RecordingStore::Query q4;
        int t4 = 0;
        auto it4 = st4.list(q4, t4);
        int na = 0, nb = 0;
        std::set<std::string> ids;
        for (auto& r : it4) { na += r.rx == "a"; nb += r.rx == "b"; ids.insert(r.id); }
        const bool good = t4 == 6 && na == 3 && nb == 3 && ids.size() == 6;
        std::printf("two receivers: %d recordings (a=%d b=%d, %zu unique ids) -> %s\n", t4, na, nb, ids.size(), good ? "PASS" : "FAIL");
        if (!good) rc = 1;
        std::filesystem::remove_all("hoptest_rec4");
    }
    std::filesystem::remove_all("hoptest_rec2");
    std::filesystem::remove_all("hoptest_rec3");
    std::filesystem::remove_all("hoptest_lists");
    std::filesystem::remove_all("hoptest_lists_empty");
    if (shapeMissing) rc = 1;
    return rc;
}
