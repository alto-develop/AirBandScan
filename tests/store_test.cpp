// Checks disk rotation, the Keep flag and selection of an SDR by serial.
#include "engine/recording_store.h"
#include "sdr/sdr_source.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

// A recording with a 1000-byte WAV, ageDays old.
static std::string add(RecordingStore& s, double ageDays)
{
    using namespace std::chrono;
    RecordingInfo r;
    r.startMs = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count()
                - (int64_t)(ageDays * 86400000.0);
    r.freqHz = 121.5e6;
    r.id = s.makeId(r.startMs, r.freqHz);
    fs::path wav = s.path(r.id, ".wav");
    fs::create_directories(wav.parent_path());
    std::ofstream(wav, std::ios::binary) << std::string(1000, 'x');
    s.add(r);
    return r.id;
}

// kind: 0 other, 1 voice, 2 doubtful; freq in Hz, ageDays old.
static std::string addKind(RecordingStore& s, double ageDays, double freqHz, int kind, double score)
{
    using namespace std::chrono;
    RecordingInfo r;
    r.startMs = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count()
                - (int64_t)(ageDays * 86400000.0);
    r.freqHz = freqHz;
    r.voice = kind == 1;
    r.doubtful = kind == 2;
    r.score = score;
    r.durationMs = 2000;
    r.reason = "test";
    r.id = s.makeId(r.startMs, r.freqHz);
    fs::path wav = s.path(r.id, ".wav");
    fs::create_directories(wav.parent_path());
    std::ofstream(wav, std::ios::binary) << std::string(100, 'x');
    s.add(r);
    return r.id;
}

static bool has(RecordingStore& s, const std::string& id)
{
    RecordingInfo r;
    return s.get(id, r);
}

int main()
{
    const fs::path dir = fs::temp_directory_path() / "airbandscan_store_test";
    fs::remove_all(dir);

    RecordingStore s;
    s.setRoot(dir.string());
    const std::string a = add(s, 4), b = add(s, 3), c = add(s, 2), d = add(s, 1);
    const uint64_t one = s.totalBytes() / 4;
    CHECK(one > 1000);

    CHECK(s.cleanup(0, 0) == 0);                     // no limits: nothing removed
    CHECK(s.setKeep(a, true));
    CHECK(s.cleanup(0, one * 2 + one / 2) == 2);     // oldest unprotected go first
    CHECK(has(s, a) && !has(s, b) && !has(s, c) && has(s, d));
    CHECK(!fs::exists(s.path(b, ".wav")));

    RecordingStore reloaded;                         // Keep survives a restart
    reloaded.setRoot(dir.string());
    reloaded.load();
    RecordingInfo r;
    CHECK(reloaded.get(a, r) && r.keep);
    CHECK(reloaded.totalBytes() > 0);

    CHECK(reloaded.cleanup(2, 0) == 0);              // too old, but kept
    CHECK(reloaded.setKeep(a, false));
    CHECK(reloaded.cleanup(2, 0) == 1);              // age limit
    CHECK(!has(reloaded, a) && has(reloaded, d));

    // ---- cap for Spectrum & undecoded ----
    {
        RecordingStore o;
        const fs::path od = fs::temp_directory_path() / "airbandscan_store_other_test";
        fs::remove_all(od);
        o.setRoot(od.string());
        const std::string v1 = addKind(o, 9, 121.0e6, 1, 0.9), d1 = addKind(o, 9, 122.0e6, 2, 0.4);
        std::vector<std::string> oth;
        for (int i = 0; i < 6; ++i) oth.push_back(addKind(o, 8 - i, 123.0e6 + i * 1000, 0, 0.1));   // oth[0] oldest
        CHECK(o.setKeep(oth[0], true));
        std::string err;
        CHECK(o.setSignal(oth[1], "comb_interference", "", "", "confirmed", err));
        CHECK(o.cleanupOther(0, 0) == 0);                 // no limit
        CHECK(o.cleanupOther(3, 0) == 3);                 // 6 -> 3 : the three oldest unprotected go, kept and labelled stay (and count)
        CHECK(has(o, oth[0]) && has(o, oth[1]) && !has(o, oth[2]) && !has(o, oth[3]) && !has(o, oth[4]) && has(o, oth[5]));
        CHECK(has(o, v1) && has(o, d1));                  // voice and doubtful are never touched
        const uint64_t each = o.totalBytes() / 6;
        CHECK(o.cleanupOther(0, each * 2) >= 1 && has(o, v1) && has(o, d1));
        fs::remove_all(od);
    }

    // ---- human signal annotation (dataset flow) ----
    {
        std::string err;
        RecordingStore t;
        t.setRoot(dir.string());
        const std::string n1 = add(t, 1);
        CHECK(!t.setSignal(n1, "no_such_type", "", "", "confirmed", err));
        CHECK(!t.setSignal(n1, "wefax", "bogus_source", "", "confirmed", err));
        CHECK(!t.setSignal(n1, "wefax", "", "", "maybe", err));
        CHECK(!t.setSignal("missing", "wefax", "", "", "confirmed", err) && err == "not found");
        CHECK(t.setSignal(n1, "tv_audio_carrier", "other_radio_station", "line1\nline2", "confirmed", err));
        RecordingInfo x;
        CHECK(t.get(n1, x) && x.sigType == "tv_audio_carrier" && x.sigState == "confirmed" && !x.voice && !x.keep);   // no side effects
        RecordingStore re;
        re.setRoot(dir.string());
        re.load();
        CHECK(re.get(n1, x) && x.sigType == "tv_audio_carrier" && x.sigSource == "other_radio_station" && x.sigNote == "line1 line2");
        CHECK(re.setSignal(n1, "", "", "", "", err));   // clear
        CHECK(re.get(n1, x) && x.sigType.empty() && x.sigState.empty());
        CHECK(re.setVoice(n1, true));
        CHECK(!re.setSignal(n1, "wefax", "", "", "confirmed", err));   // voice is never labelled
    }
    fs::remove_all(dir);
    fs::create_directories(dir);

    const std::vector<SdrDeviceInfo> devs{{0, "rtl", "00000056"}, {1, "rtl", "00000031"}};
    CHECK(findDeviceBySerial(devs, "00000031") == 1);
    CHECK(findDeviceBySerial(devs, "31") == -1);
    CHECK(findDeviceBySerial({}, "00000031") == -1);

    fs::remove_all(dir);

    // ---- three classes, days, frequency table, bulk actions ----
    {
        RecordingStore t;
        t.setRoot(dir.string());
        const std::string v1 = addKind(t, 0.0, 121.5000e6, 1, 0.9);
        const std::string d1 = addKind(t, 0.0, 121.5020e6, 2, 0.35);   // within 4 kHz of 121.5
        const std::string d2 = addKind(t, 1.5, 134.4750e6, 2, 0.45);
        const std::string o1 = addKind(t, 2.5, 131.5500e6, 0, 0.05);
        const std::string o2 = addKind(t, 2.5, 131.5500e6, 0, 0.02);
        (void)v1; (void)o2;
        int nv, no, nr;
        t.counts(nv, no, nr);
        CHECK(nv == 1 && no == 2 && nr == 2);

        int total = 0;
        RecordingStore::Query q;
        q.kind = 3; q.sort = 1; q.limit = 10;
        auto rv = t.list(q, total);
        CHECK(total == 2 && rv.size() == 2 && rv[0].score > rv[1].score);   // best score first
        q = RecordingStore::Query(); q.kind = 2; q.limit = 10;
        t.list(q, total);
        CHECK(total == 2);                                                   // review is not "other"
        CHECK(t.days(0).size() >= 3);
        CHECK(t.days(2).size() == 1 || t.days(2).size() == 2);

        auto tab = t.freqTable();
        bool saw131 = false;
        for (auto& x : tab) if (std::llround(x.freqHz / 1000.0) == 131550) saw131 = (x.other == 2);
        CHECK(saw131);

        CHECK(t.markVoiceByFreq(121.5e6, 4000.0) == 1);                      // d1 only, v1 already voice
        RecordingInfo g;
        CHECK(t.get(d1, g) && g.voice && g.ruleVoice && !g.doubtful);
        CHECK(t.setKeep(o1, true));
        CHECK(t.removeByFreq(131.55e6, 4000.0, 0) == 1);                     // kept one survives
        CHECK(has(t, o1));
        CHECK(t.setVoice(d2, false) && t.get(d2, g) && !g.doubtful && !g.voice);   // user decision

        RecordingStore again;                                                // flags survive a restart
        again.setRoot(dir.string());
        again.load();
        CHECK(again.get(d1, g) && g.voice && g.ruleVoice);
        CHECK(again.get(d2, g) && !g.doubtful);
    }

    {
        // wav_policy: only the WAV of voice recordings that have an MP3 goes; Keep, doubtful and other stay.
        fs::path wd = fs::temp_directory_path() / "airbandscan-wavpolicy";
        fs::remove_all(wd);
        RecordingStore ws;
        ws.setRoot(wd.string());
        auto withMp3 = [&](double age, int kind) {
            std::string id = addKind(ws, age, 121.5e6 + age * 1000, kind, 0.9);
            std::ofstream(ws.path(id, ".mp3"), std::ios::binary) << std::string(40, 'm');
            RecordingInfo g;
            ws.get(id, g);
            g.hasMp3 = true;
            ws.add(g);
            return id;
        };
        std::string vNew = withMp3(0.1, 1), vOld = withMp3(10, 1), dbt = withMp3(10, 2), vKeep = withMp3(10, 1);
        std::string vNoMp3 = addKind(ws, 10, 130e6, 1, 0.9);
        ws.setKeep(vKeep, true);
        int n = 0;
        CHECK(ws.applyWavPolicy(false, 0, &n) == 0 && n == 0);                  // policy off
        uint64_t freed = ws.applyWavPolicy(false, 5, &n);                       // older than 5 days
        CHECK(n == 1 && freed == 100);
        CHECK(!fs::exists(ws.path(vOld, ".wav")) && fs::exists(ws.path(vOld, ".mp3")));
        CHECK(fs::exists(ws.path(vNew, ".wav")) && fs::exists(ws.path(dbt, ".wav")) && fs::exists(ws.path(vKeep, ".wav")));
        CHECK(fs::exists(ws.path(vNoMp3, ".wav")));                             // no MP3: never removed
        RecordingInfo g;
        CHECK(ws.get(vOld, g) && !g.hasWav && g.hasMp3);
        freed = ws.applyWavPolicy(true, 0, &n);                                 // mp3_only
        CHECK(n == 1 && !fs::exists(ws.path(vNew, ".wav")));
        CHECK(fs::exists(ws.path(dbt, ".wav")) && fs::exists(ws.path(vKeep, ".wav")) && fs::exists(ws.path(vNoMp3, ".wav")));
        RecordingStore again;                                                   // survives a restart
        again.setRoot(wd.string());
        again.load();
        CHECK(again.get(vNew, g) && !g.hasWav && g.hasMp3);
        CHECK(RecordingStore::peaksOf({}).size() == 220);
        // digital class and widths survive a restart and reach the frequency table
        RecordingInfo dg;
        again.get(vNoMp3, dg);
        dg.digClass = "12k5";
        dg.snrDb = 17.5;
        dg.vadFrac = 0.5;
        dg.bw6Hz = 9375;
        dg.bw15Hz = 14000;
        again.add(dg);
        RecordingStore third;
        third.setRoot(wd.string());
        third.load();
        RecordingInfo dg2;
        CHECK(third.get(vNoMp3, dg2) && dg2.digClass == "12k5" && std::fabs(dg2.bw6Hz - 9375) < 1 && std::fabs(dg2.snrDb - 17.5) < 0.01);
        bool seen = false;
        for (auto& fs2 : third.freqTable())
            if (fs2.digN == 1 && fs2.digClasses.count("12k5") && fs2.bwN == 1) seen = true;
        CHECK(seen);
        fs::remove_all(wd);
    }

    fs::remove_all(dir);
    std::printf(failures ? "FAILED\n" : "PASS\n");
    return failures ? 1 : 0;
}
