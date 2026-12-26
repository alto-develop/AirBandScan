// Dataset capture: SHA-256, the quarantine (write, purge, TTL, quota, non-blocking queue) and the privacy gate
// on simulated signals. ninja -C build dataset_test && ./build/dataset_test
#include "engine/dataset_store.h"
#include "engine/freq_registry.h"
#include "dsp/channelizer.h"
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

    // ---- the captured window really is as wide as dataset_window_khz says ----
    for (double wk : {25.0, 60.0})
    {
        auto gainAt = [&](double offHz) {
            Channelizer ch(2.4e6, 0.0, wk * 1000.0, std::round(wk * 1280.0 / 100.0) * 100.0);
            std::vector<float> in(2 * 2400000);
            for (int i = 0; i < 2400000; ++i) { const double ph = 2 * M_PI * offHz * i / 2.4e6; in[2 * i] = (float)std::cos(ph); in[2 * i + 1] = (float)std::sin(ph); }
            std::vector<std::complex<float>> out;
            ch.process(in.data(), 2400000, out);
            double p = 0;
            const size_t n0 = out.size() / 2;
            for (size_t i = n0; i < out.size(); ++i) p += std::norm(out[i]);
            return 10 * std::log10(p / (out.size() - n0));
        };
        const double inside = gainAt(wk * 1000.0 * 0.35), edge = gainAt(wk * 1000.0 * 0.5), outside = gainAt(wk * 1000.0 * 0.85);
        std::printf("window %.0f kHz: +35%% %.1f dB, edge %.1f dB, +85%% %.1f dB\n", wk, inside, edge, outside);
        CHECK(inside > -1.0);                    // flat inside the window
        CHECK(edge < -2.0 && edge > -12.0);      // the nominal edge is the ~-6 dB point
        CHECK(outside < -30.0);                  // outside it is rejected
    }

    // ---- dataset_max_per_freq: enough unlabeled clips of a channel -> no more are stored ----
    {
        const std::string r3 = "datasettest_limit";
        fs::remove_all(r3);
        DatasetStore d;
        d.configure(r3, 1024, 7);
        d.setMaxPerFreq(3);
        auto at = [&](const std::string& id, double f, float seed) { DatasetCandidate c = cand(id, 500, seed); c.freqHz = f; return c; };
        auto feed = [&](const DatasetCandidate& c) {   // one at a time: the queue is bounded and drops when full
            const uint64_t n0 = d.stats().written + d.stats().skippedLimit;
            CHECK(d.submit(DatasetCandidate(c)));
            for (int i = 0; i < 200 && d.stats().written + d.stats().skippedLimit == n0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        };
        for (int i = 0; i < 6; ++i) feed(at("a" + std::to_string(i), 127.2170e6, 0.01f * i));   // one channel
        feed(at("b0", 127.2420e6, 0.5f));                                                          // another channel
        CHECK(d.stats().written == 4 && d.stats().skippedLimit == 3);
        // labelling a sample frees nothing (it is no longer unlabeled, so the channel has room again); purging does too
        CHECK(d.annotate("a0", "comb_interference", "", "", "confirmed"));
        feed(at("a6", 127.2170e6, 0.9f));
        CHECK(d.stats().written == 5);
        feed(at("a7", 127.2170e6, 0.95f));   // 3 unlabeled again (a1, a2, a6)
        CHECK(d.stats().skippedLimit == 4 && d.stats().written == 5);
        d.setMaxPerFreq(0);                       // off: everything is stored again
        feed(at("a8", 127.2170e6, 0.97f));
        CHECK(d.stats().written == 6);
        fs::remove_all(r3);
    }

    // ---- occupied band measured on the clip itself ----
    {
        const double R = 32000, W = 25000;
        auto mk = [&](std::vector<double> tones, double noise, size_t n = 32000 * 4) {
            std::vector<std::complex<float>> v(n);
            unsigned s = 12345;
            auto rnd = [&]() { s = s * 1664525u + 1013904223u; return (double)(s >> 8) / (double)(1 << 24) - 0.5; };
            for (size_t i = 0; i < n; ++i)
            {
                std::complex<double> x(noise * rnd() * 3.4, noise * rnd() * 3.4);
                for (double f : tones) x += std::polar(0.3, 2 * M_PI * f * (double)i / R);
                v[i] = std::complex<float>((float)x.real(), (float)x.imag());
            }
            return v;
        };
        auto one = measureOccupiedBand(mk({3000}, 0.05), R, W);
        std::printf("tone +3 kHz: valid=%d [%.0f, %.0f] over floor %.1f dB atEdge=%d\n", one.valid, one.lowHz, one.highHz, one.peakOverFloorDb, one.atEdge);
        CHECK(one.valid && one.lowHz > 2800 && one.highHz < 3200 && !one.atEdge);
        std::vector<double> comb;
        for (int k = -10; k <= 10; ++k) comb.push_back(k * 1000.0);
        auto cm = measureOccupiedBand(mk(comb, 0.05), R, W);
        std::printf("comb +-10 kHz: valid=%d [%.0f, %.0f] atEdge=%d\n", cm.valid, cm.lowHz, cm.highHz, cm.atEdge);
        CHECK(cm.valid && cm.atEdge && cm.lowHz < -9500 && cm.highHz > 9500);
        auto two = measureOccupiedBand(mk({4500, -11000}, 0.05), R, W);
        CHECK(two.valid && two.atEdge);                                          // a line near the window edge: the box would be unreliable
        auto nz = measureOccupiedBand(mk({}, 0.05), R, W);
        CHECK(!nz.valid && nz.reason == "not_above_noise");
        CHECK(!measureOccupiedBand(mk({3000}, 0.05, 2000), R, W).valid);         // too short
        // through write(): a +3 kHz tone gets a box around window centre + 3 kHz from the clip itself, with no scanner measurement
        const std::string r4 = "datasettest_occ";
        fs::remove_all(r4);
        DatasetStore d;
        d.configure(r4, 1024, 7);
        DatasetCandidate c = cand("occ", 0);
        c.iq = mk({3000}, 0.05); c.windowCenterHz = 125.4833e6; c.windowWidthHz = W;
        CHECK(d.submit(std::move(c)));
        CHECK(waitFor(d, 1));
        const std::string m = slurp(fs::path(r4) / "quarantine" / "occ.sigmf-meta");
        CHECK(m.find("\"abs:measured_from\": \"clip_psd\"") != std::string::npos && m.find("\"abs:box_uncertain\": false") != std::string::npos);
        const size_t lo = m.find("\"core:freq_lower_edge\": "), hi = m.find("\"core:freq_upper_edge\": ");
        CHECK(lo != std::string::npos && hi != std::string::npos);
        if (lo != std::string::npos && hi != std::string::npos)
            CHECK(std::atof(m.c_str() + lo + 24) < 125.4863e6 && std::atof(m.c_str() + lo + 24) > 125.4858e6 && std::atof(m.c_str() + hi + 24) > 125.4863e6 && std::atof(m.c_str() + hi + 24) < 125.4868e6);
        CHECK(m.find("\"abs:box_source\": \"clip_psd\"") != std::string::npos);
        fs::remove_all(r4);
    }

    // ---- shape metadata and the suggested box ----
    {
        const std::string r2 = "datasettest_shape";
        fs::remove_all(r2);
        DatasetStore d;
        d.configure(r2, 1024, 7);
        auto with = [&](const std::string& id, double bw6, double lo, double hi, bool scannerEdge, float seed) {
            DatasetCandidate c = cand(id, 1000, seed);
            c.windowCenterHz = 125.4833e6; c.windowWidthHz = 25000; c.bw6Hz = bw6; c.bw15Hz = bw6 >= 0 ? bw6 * 1.5 : -1;
            c.measuredLowHz = lo; c.measuredHighHz = hi; c.boxMarginHz = 586; c.shapeAtScannerEdge = scannerEdge;
            return c;
        };
        const uint64_t w0 = d.stats().written;
        d.submit(with("ok", 6000, 125.4803e6, 125.4863e6, false, 0.1f));
        d.submit(with("edge", 30000, 125.4683e6, 125.4983e6, false, 0.2f));      // wider than the window
        d.submit(with("scanedge", 4000, 125.4813e6, 125.4853e6, true, 0.3f));    // reaches the scanner window edge
        d.submit(with("none", -1, 0, 0, false, 0.4f));                            // not measured
        CHECK(waitFor(d, w0 + 4));
        auto meta = [&](const char* id) { return slurp(fs::path(r2) / "quarantine" / (std::string(id) + ".sigmf-meta")); };
        const std::string ok = meta("ok");
        CHECK(ok.find("\"abs:box_uncertain\": false") != std::string::npos && ok.find("\"abs:touches_window_edge\": false") != std::string::npos);
        CHECK(ok.find("\"core:freq_lower_edge\": 125479714") != std::string::npos && ok.find("\"core:freq_upper_edge\": 125486886") != std::string::npos);
        CHECK(ok.find("\"abs:box_source\": \"scanner_bw6\"") != std::string::npos && ok.find("\"abs:box_confirmed\": false") != std::string::npos);
        CHECK(ok.find("\"core:sample_count\": 1000") != std::string::npos);                  // time extent = the clip
        CHECK(ok.find("\"abs:window_width_hz\": 25000") != std::string::npos && ok.find("\"abs:measured_lower_edge_hz\": 125480300") != std::string::npos);
        for (const char* id : {"edge", "scanedge", "none"})
            CHECK(meta(id).find("\"core:freq_lower_edge\"") == std::string::npos && meta(id).find("\"abs:box_uncertain\": true") != std::string::npos);
        CHECK(meta("edge").find("touches_capture_window_edge") != std::string::npos);
        CHECK(meta("scanedge").find("touches_scanner_window_edge") != std::string::npos);
        CHECK(meta("none").find("\"abs:bw6_hz\": null") != std::string::npos && meta("none").find("\"abs:touches_window_edge\": null") != std::string::npos && meta("none").find("not_measured") != std::string::npos);
        // a person confirms: annotation and export still work and carry the uncertainty flag
        CHECK(d.annotate("ok", "tv_audio_carrier", "", "", "confirmed") && d.annotate("none", "plain_noise", "", "", "confirmed"));
        auto er = d.exportZip(r2 + "/x.zip");
        CHECK(er.samples == 2);
        CHECK(std::system(("python3 -c \"import zipfile,json; z=zipfile.ZipFile('" + r2 + "/x.zip'); s={x['signal_type']:x for x in json.loads(z.read('manifest.json'))['samples']}; "
                           "assert s['tv_audio_carrier']['box_uncertain'] is False and s['tv_audio_carrier']['bw6_hz']==6000 and s['plain_noise']['box_uncertain'] is True and s['plain_noise']['bw6_hz'] is None\"").c_str()) == 0);
        // an OLD clip (no shape fields at all) is still annotated and exported
        {
            std::string m = slurp(fs::path(r2) / "quarantine" / "none.sigmf-meta");
            size_t a = m.find("  \"abs:window_center_hz\""), b = m.find("  \"abs:annotation_state\"");
            m.erase(a, b - a);
            size_t an = m.find("\"annotations\": ["); m.replace(an, std::string::npos, "\"annotations\": []\n}\n");
            std::ofstream(fs::path(r2) / "quarantine" / "none.sigmf-meta", std::ios::binary | std::ios::trunc) << m;
            CHECK(d.annotate("none", "cw", "", "", "confirmed"));
            CHECK(d.exportZip(r2 + "/y.zip").samples == 2);
        }
        fs::remove_all(r2);
    }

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
        SimSource::signals = {{118.500e6, 6.0, 8.0, 2.0, 2}};   // an AM carrier: steady, no speech
        DatasetStore ds;
        ds.configure("datasettest_off", 1024, 7);
        auto r = runScan(c, "datasettest_rec0", ds, 18);
        CHECK(r.rec > 0);
        CHECK(ds.stats().written == 0 && ds.stats().files == 0 && !fs::exists("datasettest_off"));
    }
    // 2. capture on: the steady carrier is a reliable non-voice -> one clip of the configured length at 32 kHz
    {
        SimSource::signals = {{118.500e6, 6.0, 8.0, 2.0, 2}};
        Config on = c;
        on.datasetCapture = true;
        on.startLevelDb = 20;   // the shape is measured on the opening frame and needs a peak >= 8 dB: open on a clear signal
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
        for (auto& e : fs::directory_iterator("datasettest_on/quarantine"))
            if (e.path().extension() == ".sigmf-meta")
            {
                const std::string m = slurp(e.path());
                std::printf("  meta: window %s, bw6 present=%d box_uncertain=%s\n", m.find("\"abs:window_width_hz\": 25000") != std::string::npos ? "25 kHz" : "?",
                            m.find("\"abs:bw6_hz\": null") == std::string::npos, m.find("\"abs:box_uncertain\": false") != std::string::npos ? "false" : "true");
                CHECK(m.find("\"abs:window_width_hz\": 25000") != std::string::npos && m.find("\"abs:capture_profile\": \"VHF_25K\"") != std::string::npos);
                CHECK(m.find("\"abs:bw6_hz\": null") == std::string::npos);                               // measured on the opening frame
                if (m.find("\"abs:box_uncertain\": false") != std::string::npos)
                {
                    const size_t lo = m.find("\"core:freq_lower_edge\": "), hi = m.find("\"core:freq_upper_edge\": ");
                    CHECK(lo != std::string::npos && hi != std::string::npos);
                    if (lo != std::string::npos && hi != std::string::npos)
                        CHECK(std::atof(m.c_str() + lo + 24) < 118.5e6 && std::atof(m.c_str() + hi + 24) > 118.5e6);   // the carrier is inside its box
                }
            }
    }
    // 2b. wider window: parameter reaches the clip (profile name, window, sample rate)
    {
        SimSource::signals = {{118.500e6, 6.0, 8.0, 2.0, 2}};
        Config on = c;
        on.datasetCapture = true;
        on.datasetWindowKhz = 60;
        DatasetStore ds;
        ds.configure("datasettest_win", 1024, 7);
        runScan(on, "datasettest_rec3", ds, 18);
        waitFor(ds, 1, 3000);
        CHECK(ds.stats().written >= 1 && fs::exists("datasettest_win/quarantine"));
        if (fs::exists("datasettest_win/quarantine"))
            for (auto& e : fs::directory_iterator("datasettest_win/quarantine"))
                if (e.path().extension() == ".sigmf-meta")
                {
                    const std::string m = slurp(e.path());
                    CHECK(m.find("\"abs:window_width_hz\": 60000") != std::string::npos && m.find("\"abs:capture_profile\": \"EXP_60K\"") != std::string::npos);
                    const size_t sr = m.find("\"core:sample_rate\": ");
                    const double rate = sr == std::string::npos ? 0 : std::atof(m.c_str() + sr + 20);
                    std::printf("  60 kHz window: iq rate %.0f Hz\n", rate);
                    CHECK(rate >= 76000 && rate <= 90000);   // 1.28 x window, rounded to a smooth decimation of the SDR rate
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
    for (const char* d : {"datasettest_off", "datasettest_on", "datasettest_voice", "datasettest_win", "datasettest_rec3", "datasettest_rec0", "datasettest_rec1", "datasettest_rec2"}) fs::remove_all(d);
    std::printf(failures ? "FAILED\n" : "dataset_test PASS\n");
    return failures ? 1 : 0;
}
