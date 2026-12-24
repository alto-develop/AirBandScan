// Dataset capture: SHA-256, the quarantine (write, purge, TTL, quota, non-blocking queue) and the privacy gate
// on simulated signals. ninja -C build dataset_test && ./build/dataset_test
#include "engine/dataset_store.h"
#include "engine/freq_registry.h"
#include "engine/scanner.h"
#include "engine/recording_store.h"
#include "sim_source.h"
#include "util/log.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <thread>

namespace fs = std::filesystem;
std::vector<SimSignal> SimSource::signals;
double SimSource::jamFromSec = 0, SimSource::jamFactor = 1;

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

static DatasetCandidate cand(const std::string& id, size_t n, float seed = 0.f)
{
    DatasetCandidate c;
    c.id = id; c.receiver = "main"; c.sensorId = "abs_main"; c.hardwareProfile = "rtlsdr";
    c.freqHz = 125.4833e6; c.sdrCenterHz = 125.0e6; c.sdrRateHz = 2.4e6; c.iqRateHz = 32000;
    c.startMs = 1798100000000LL; c.classifierReason = "steady signal";
    c.iq.assign(n, std::complex<float>(0.1f + seed, -0.2f));
    return c;
}

static std::string slurp(const fs::path& p)
{
    std::ifstream f(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

static bool waitFor(DatasetStore& d, uint64_t written, int ms = 5000)
{
    for (int i = 0; i < ms / 20; ++i)
    {
        if (d.stats().written >= written) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return false;
}

struct ScanOut { size_t rec = 0, voiceOrDoubtful = 0; };
static ScanOut runScan(const Config& base, const char* dir, DatasetStore& ds, int seconds)
{
    Config c = base;
    fs::remove_all(dir);
    c.recordingsDir = dir;
    FreqRegistry reg;
    RecordingStore store;
    store.setRoot(dir);
    Scanner sc(store, reg);
    sc.setDataset(&ds);
    std::string err;
    ScanOut out;
    if (!sc.start(c, err)) { std::printf("start failed: %s\n", err.c_str()); ++failures; return out; }
    std::this_thread::sleep_for(std::chrono::seconds(seconds));
    sc.stop();
    RecordingStore::Query q;
    int total = 0;
    for (auto& r : store.list(q, total))
    {
        ++out.rec;
        if (r.voice || r.doubtful) ++out.voiceOrDoubtful;
        std::printf("  rec %.4f MHz voice=%d doubtful=%d vad=%.2f voiced=%.2f (%s)\n", r.freqHz / 1e6, r.voice, r.doubtful, r.vadFrac, r.voicedFrac, r.reason.c_str());
    }
    return out;
}

int main()
{
    // SHA-256 test vectors
    CHECK(DatasetStore::sha256Hex("abc", 3) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(DatasetStore::sha256Hex("", 0) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");

    const std::string root = "datasettest_store";
    fs::remove_all(root);
    {
        DatasetStore d;
        d.configure(root, 1024, 7);
        CHECK(d.submit(cand("20261224-090000_125.483MHz", 32000 * 4)));
        CHECK(waitFor(d, 1));
        const fs::path q = fs::path(root) / "quarantine";
        const std::string meta = slurp(q / "20261224-090000_125.483MHz.sigmf-meta");
        CHECK(fs::file_size(q / "20261224-090000_125.483MHz.sigmf-data") == 32000 * 4 * 8);
        CHECK(meta.find("\"abs:annotation_state\": \"unlabeled\"") != std::string::npos);
        CHECK(meta.find("\"core:datatype\": \"cf32_le\"") != std::string::npos);
        CHECK(meta.find("\"abs:sample_id\": \"") != std::string::npos && meta.find("abs:freq_hz\": 125483300") != std::string::npos);
        CHECK(meta.find("token") == std::string::npos && meta.find("password") == std::string::npos);
        CHECK(d.stats().files == 1);

        // human annotation: confirmed clips are protected from TTL/quota, the meta carries type and source
        CHECK(!d.annotate("nope", "wefax", "", "", "confirmed"));
        CHECK(d.annotate("20261224-090000_125.483MHz", "tv_audio_carrier", "other_radio_station", "TV \"audio\"", "confirmed"));
        {
            const std::string m = slurp(fs::path(root) / "quarantine" / "20261224-090000_125.483MHz.sigmf-meta");
            CHECK(m.find("\"abs:annotation_state\": \"confirmed\"") != std::string::npos);
            CHECK(m.find("\"abs:signal_type\": \"tv_audio_carrier\"") != std::string::npos);
            CHECK(m.find("\"abs:source_confirmed\": true") != std::string::npos);
            CHECK(m.find("TV \\\"audio\\\"") != std::string::npos);                // escaped note
            CHECK(m.find("\"annotations\"") != std::string::npos && m.find("\"abs:sample_id\"") != std::string::npos);
            for (const char* ext : {".sigmf-data", ".sigmf-meta"})
                fs::last_write_time(fs::path(root) / "quarantine" / (std::string("20261224-090000_125.483MHz") + ext), fs::file_time_type::clock::now() - std::chrono::hours(24 * 30));
            d.sweep();
            CHECK(fs::exists(fs::path(root) / "quarantine" / "20261224-090000_125.483MHz.sigmf-meta"));   // 30 days old but confirmed
            CHECK(d.annotate("20261224-090000_125.483MHz", "", "", "", ""));                              // clear -> unlabeled again
            CHECK(slurp(fs::path(root) / "quarantine" / "20261224-090000_125.483MHz.sigmf-meta").find("\"abs:annotation_state\": \"unlabeled\"") != std::string::npos);
            fs::last_write_time(fs::path(root) / "quarantine" / "20261224-090000_125.483MHz.sigmf-data", fs::file_time_type::clock::now());   // the test aged it by hand
        }

        // ---- export: only confirmed samples, valid ZIP with manifest ----
        {
            CHECK(d.submit(cand("exp_a", 3200)) && d.submit(cand("exp_b", 3200, 0.3f)) && d.submit(cand("exp_c", 3200, 0.6f)));
            CHECK(waitFor(d, 4));
            CHECK(d.annotate("exp_a", "wefax", "unknown", "fax", "confirmed"));
            CHECK(d.annotate("exp_b", "comb_interference", "switching_power_supply", "", "rejected"));   // rejected: not exported
            // exp_c stays unlabeled
            const std::string zp = "datasettest_export/out.zip";
            auto er = d.exportZip(zp);
            CHECK(er.error.empty() && er.samples == 1 && er.skipped >= 2);
            CHECK(fs::exists(zp) && !fs::exists(zp + ".part"));
            const int rc = std::system(("python3 -c \"import zipfile,json,sys; z=zipfile.ZipFile('" + zp + "'); assert z.testzip() is None; "
                                        "m=json.loads(z.read('manifest.json')); s=m['samples']; assert len(s)==1 and s[0]['global_class_id']==0 and s[0]['signal_type']=='wefax'; "
                                        "n=s[0]['sample_id']; assert len(z.read('iq/'+n+'.sigmf-data'))==3200*8; json.loads(z.read('iq/'+n+'.sigmf-meta')); "
                                        "assert 'manifest.csv' in z.namelist() and 'README.txt' in z.namelist()\"").c_str());
            CHECK(rc == 0);
            CHECK(d.annotate("exp_c", "comb_interference", "", "", "confirmed"));
            auto e2 = d.exportZip("datasettest_export/out2.zip");
            CHECK(e2.samples == 2 && std::string(slurp("datasettest_export/out2.zip")).find("manifest.json") != std::string::npos);
            CHECK(d.purge("exp_a") == 2 && d.purge("exp_b") == 2 && d.purge("exp_c") == 2);
            CHECK(d.exportZip("datasettest_export/none.zip").samples == 0 && !fs::exists("datasettest_export/none.zip"));
            fs::remove_all("datasettest_export");
        }

        // purge by id (e.g. "It's voice") and by frequency (rule voice)
        CHECK(d.purge("20261224-090000_125.483MHz") == 2);
        CHECK(d.stats().files == 0);
        { const uint64_t w0 = d.stats().written; CHECK(d.submit(cand("a", 1000)) && d.submit(cand("b", 1000, 0.5f)));
        CHECK(waitFor(d, w0 + 2)); }
        CHECK(d.purgeByFreq(125.4833e6 + 2000, 4000) == 2 && d.stats().files == 0);

        // TTL: an old clip is removed, a new one stays
        const uint64_t w1 = d.stats().written;
        CHECK(d.submit(cand("old", 1000)) && d.submit(cand("new", 1000, 0.2f)));
        CHECK(waitFor(d, w1 + 2));
        for (const char* ext : {".sigmf-data", ".sigmf-meta"})
            fs::last_write_time(q / (std::string("old") + ext), fs::file_time_type::clock::now() - std::chrono::hours(24 * 8));
        d.sweep();
        CHECK(!fs::exists(q / "old.sigmf-meta") && fs::exists(q / "new.sigmf-meta"));
        CHECK(d.purge("new") == 2);

        // quota: 0.2 MB keeps only the newest of three 100 kB clips
        d.configure(root, 0.25, 7);
        for (int i = 0; i < 3; ++i)
        {
            const uint64_t w2 = d.stats().written;
            CHECK(d.submit(cand("q" + std::to_string(i), 12500, 0.1f * i)));   // 100 kB each
            CHECK(waitFor(d, w2 + 1));
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
        }
        d.sweep();
        CHECK(d.stats().bytes <= 0.25 * 1024 * 1024);
        CHECK(fs::exists(q / "q2.sigmf-data") && !fs::exists(q / "q0.sigmf-data"));
    }
    {
        // a slow disk never blocks the caller: the queue is bounded and drops are counted
        DatasetStore d;
        d.configure(root, 1024, 7);
        d.setTestDelayMs(300);
        double worst = 0;
        int dropped = 0;
        for (int i = 0; i < 40; ++i)
        {
            auto t = std::chrono::steady_clock::now();
            if (!d.submit(cand("s" + std::to_string(i), 100))) ++dropped;
            worst = std::max(worst, std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count());
        }
        std::printf("slow disk: worst submit %.3f ms, dropped %d of 40\n", worst * 1e3, dropped);
        CHECK(worst < 0.01 && dropped >= 30 && d.stats().dropped == (uint64_t)dropped);
    }
    fs::remove_all(root);

    // ---- privacy gate on simulated signals ----
    Config c;
    c.device = "sim";
    c.sampleRate = 2.4e6;
    c.mp3Auto = false;
    std::string err;
    parseRanges("118-119", c.ranges, err);
    c.datasetClipS = 3;

    // 1. capture off (default): nothing is written, no directory appears
    {
        SimSource::signals = {{118.500e6, 6.0, 8.0, 0.5, 2}};   // an AM carrier: steady, no speech
        DatasetStore ds;
        ds.configure("datasettest_off", 1024, 7);
        auto r = runScan(c, "datasettest_rec0", ds, 18);
        CHECK(r.rec > 0);
        CHECK(ds.stats().written == 0 && ds.stats().files == 0 && !fs::exists("datasettest_off"));
    }
    // 2. capture on: the steady carrier is a reliable non-voice -> one clip of the configured length at 32 kHz
    {
        SimSource::signals = {{118.500e6, 6.0, 8.0, 0.5, 2}};
        Config on = c;
        on.datasetCapture = true;
        DatasetStore ds;
        ds.configure("datasettest_on", 1024, 7);
        auto r = runScan(on, "datasettest_rec1", ds, 18);
        waitFor(ds, 1, 3000);
        std::printf("capture on: %zu recordings, written %llu\n", r.rec, (unsigned long long)ds.stats().written);
        CHECK(r.rec > 0 && r.voiceOrDoubtful == 0);
        CHECK(ds.stats().written >= 1);
        CHECK(fs::exists("datasettest_on/quarantine"));
        if (fs::exists("datasettest_on/quarantine"))
        for (auto& e : fs::directory_iterator("datasettest_on/quarantine"))
            if (e.path().extension() == ".sigmf-data")
            {
                const size_t samples = fs::file_size(e.path()) / 8;
                std::printf("  clip %s: %zu samples\n", e.path().filename().c_str(), samples);
                CHECK(samples > 32000 && samples <= 32000 * 3 + 64);
            }
    }
    // 3. speech-like signal: whatever the classifier says, a voice/doubtful recording never produces a clip
    {
        SimSource::signals = {{118.500e6, 6.0, 8.0, 0.3, 1}};
        Config on = c;
        on.datasetCapture = true;
        on.modulation = "usb";
        on.keepOther = true;
        DatasetStore ds;
        ds.configure("datasettest_voice", 1024, 7);
        auto r = runScan(on, "datasettest_rec2", ds, 18);
        waitFor(ds, 1, 2000);
        std::printf("speech-like: %zu recordings (%zu voice/doubtful), written %llu\n", r.rec, r.voiceOrDoubtful, (unsigned long long)ds.stats().written);
        if (r.rec > 0 && r.voiceOrDoubtful == r.rec) CHECK(ds.stats().written == 0);
    }
    for (const char* d : {"datasettest_off", "datasettest_on", "datasettest_voice", "datasettest_rec0", "datasettest_rec1", "datasettest_rec2"}) fs::remove_all(d);
    std::printf(failures ? "FAILED\n" : "dataset_test PASS\n");
    return failures ? 1 : 0;
}
