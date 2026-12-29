// AirBandScan — automatic VHF airband scanner and voice recorder with a web interface.
//
// Headless: scans the configured VHF airband ranges, records every AM voice
// transmission to WAV + MP3, and serves a browser UI (recordings, spectrum,
// undecoded signals, settings). Runs on Windows and Linux.

#include "audio/audio_files.h"
#include "sat/offline.h"
#include "util/log.h"
#include "version.h"
#include "web/api.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>

namespace fs = std::filesystem;

static std::atomic<bool> g_quit{false};

static void onSignal(int) { g_quit = true; }

static uint64_t gbToBytes(double gb) { return gb > 0 ? (uint64_t)(gb * 1e9) : 0; }

static void usage()
{
    std::printf(
        "AirBandScan %s - automatic VHF airband scanner\n\n"
        "usage: airbandscan [options]\n"
        "  -c, --config FILE   configuration file (default: airband.conf)\n"
        "  -p, --port N        web interface port (overrides config)\n"
        "  -d, --dir DIR       recordings directory (overrides config)\n"
        "      --no-autostart  start with the scanner stopped\n"
        "  -h, --help          this help\n"
        "\n"
        "decode a recording and exit (pictures are written to -o DIR, default .):\n"
        "      --decode-sstv FILE    SSTV from receiver audio (WAV)\n"
        "      --decode-lrpt FILE    Meteor-M LRPT from an IQ WAV centred on the signal,\n"
        "                            8-bit soft symbols (.s) or CADUs (.cadu)\n"
        "      --meteor m2x|m2       m2x = Meteor-M N2-3 / N2-4 (default), m2 = old N2\n"
        "  -o, --out DIR             output directory\n",
        AIRBANDSCAN_VERSION);
}

int main(int argc, char** argv)
{
    App app;
    int portOverride = 0;
    std::string dirOverride;
    bool noAutostart = false;
    std::string decodeSstv, decodeLrpt, outDir = ".", meteor = "m2x";

    for (int i = 1; i < argc; ++i)
    {
        std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) { usage(); std::exit(2); }
            return argv[++i];
        };
        if (a == "-c" || a == "--config") app.cfgPath = next();
        else if (a == "-p" || a == "--port") portOverride = std::atoi(next().c_str());
        else if (a == "-d" || a == "--dir") dirOverride = next();
        else if (a == "--no-autostart") noAutostart = true;
        else if (a == "--decode-sstv") decodeSstv = next();
        else if (a == "--decode-lrpt") decodeLrpt = next();
        else if (a == "--meteor") meteor = next();
        else if (a == "-o" || a == "--out") outDir = next();
        else if (a == "-h" || a == "--help") { usage(); return 0; }
        else { std::fprintf(stderr, "unknown option: %s\n", a.c_str()); usage(); return 2; }
    }

    if (!decodeSstv.empty()) return decodeSstvFile(decodeSstv, outDir);
    if (!decodeLrpt.empty())
    {
        if (meteor != "m2x" && meteor != "m2") { std::fprintf(stderr, "--meteor: m2x or m2\n"); return 2; }
        return decodeLrptFile(decodeLrpt, outDir, meteor);
    }

    std::string err;
    if (fs::exists(app.cfgPath))
    {
        if (!app.cfg.load(app.cfgPath, err))
        {
            std::fprintf(stderr, "config error in %s: %s\n", app.cfgPath.c_str(), err.c_str());
            return 1;
        }
    }
    else
    {
        app.cfg.save(app.cfgPath);
        logWrite("[main] wrote default configuration to %s", app.cfgPath.c_str());
    }
    if (portOverride > 0) app.cfg.httpPort = portOverride;
    if (!dirOverride.empty()) app.cfg.recordingsDir = dirOverride;

    logWrite("[main] AirBandScan %s, MP3 encoder: %s", AIRBANDSCAN_VERSION, mp3Backend().c_str());

    app.store.setRoot(app.cfg.recordingsDir);
    app.store.load();
    app.store.cleanup(app.cfg.retentionDays, gbToBytes(app.cfg.maxStorageGb));
    app.store.cleanupOther(app.cfg.maxOtherCount, gbToBytes(app.cfg.maxOtherGb));
    app.setStoreRoots(app.cfg);
    app.applyLists(app.cfg);
    app.store.setAddListener([&app](const RecordingInfo& r) { app.telegram.onRecording(r); app.quarantine.onRecording(r, app.registry); });
    app.hub.setProvider([&app] { return app.hubSensors(); });
    app.hub.configure(app.cfg);
    app.refreshReceivers(app.cfg);
    {   // evidence of real traffic from the stored recordings, so the quarantine does not start blind
        const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        const int64_t span = (int64_t)std::max(1, app.cfg.quarantineVoiceGuardH) * 3600000;
        for (auto& r : app.store.between(nowMs - span, nowMs + 60000))
            if (r.voice || r.doubtful || r.keep || r.manual) app.quarantine.noteVoice(r.freqHz, r.startMs);
    }

    if (!app.http.start(app.cfg.httpBind, app.cfg.httpPort,
                        [&app](const HttpRequest& r) { return app.route(r); }, err))
    {
        std::fprintf(stderr, "web server: %s\n", err.c_str());
        return 1;
    }
    logWrite("[main] web interface: http://localhost:%d/", app.cfg.httpPort);

    if (app.cfg.autostart && !noAutostart)
    {
        if (!app.startActive(err))
            logWrite("[main] %s not started: %s (fix it in Settings)",
                     app.cfg.runMode == "satellite" ? "satellite receiver" : "scanner", err.c_str());
    }

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);

    auto lastCleanup = std::chrono::steady_clock::now();
    auto lastLists = lastCleanup;
    while (!g_quit)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        if (std::chrono::steady_clock::now() - lastLists > std::chrono::seconds(2))
        {
            lastLists = std::chrono::steady_clock::now();
            app.registry.reloadIfChanged();
        }
        // Every minute: a size limit on a small disk cannot wait an hour.
        if (std::chrono::steady_clock::now() - lastCleanup > std::chrono::minutes(1))
        {
            lastCleanup = std::chrono::steady_clock::now();
            int days, otherCount;
            double gb, otherGb;
            {
                std::lock_guard<std::mutex> lk(app.cfgMtx);
                days = app.cfg.retentionDays;
                gb = app.cfg.maxStorageGb;
                otherCount = app.cfg.maxOtherCount;
                otherGb = app.cfg.maxOtherGb;
            }
            std::string wavPolicy;
            int wavDays;
            {
                std::lock_guard<std::mutex> lk(app.cfgMtx);
                wavPolicy = app.cfg.wavPolicy;
                wavDays = app.cfg.wavDays;
            }
            app.store.cleanup(days, gbToBytes(gb));
            app.store.cleanupOther(otherCount, gbToBytes(otherGb));
            int n = 0;
            uint64_t freed = app.store.applyWavPolicy(wavPolicy == "mp3_only", wavDays, &n);
            if (n) logWrite("[store] wav_policy: removed %d WAV files of voice recordings (the MP3 stays), %.1f MB freed", n, freed / 1048576.0);
        }
    }

    logWrite("[main] shutting down");
    app.stopAll();
    app.http.stop();
    return 0;
}
