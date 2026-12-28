#include "web/api.h"
#include "engine/signal_types.h"

#include "audio/audio_files.h"
#include "util/log.h"
#include "version.h"

#include <cmath>
#include <ctime>
#include <chrono>
#include <algorithm>
#include <cstdint>
#include <vector>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>

namespace fs = std::filesystem;

// Generated at build time from src/web/ui.html (see cmake/embed.cmake).
extern const unsigned char kUiHtml[];
extern const size_t kUiHtmlSize;

namespace {

std::string fmt(double v, int prec)
{
    if (!std::isfinite(v)) return "0";
    char b[48];
    std::snprintf(b, sizeof(b), "%.*f", prec, v);
    return b;
}

std::string recJson(const RecordingInfo& r)
{
    std::ostringstream o;
    o << "{\"id\":" << jsonEscape(r.id) << ",\"t\":" << r.startMs << ",\"d\":" << r.durationMs
      << ",\"f\":" << fmt(r.freqHz, 1) << ",\"pk\":" << fmt(r.peakDb, 1) << ",\"lv\":" << fmt(r.levelDbfs, 1)
      << ",\"v\":" << (r.voice ? 1 : 0) << ",\"m\":" << (r.manual ? 1 : 0) << ",\"s\":" << fmt(r.score, 2)
      << ",\"vf\":" << fmt(r.voicedFrac, 2) << ",\"ls\":" << fmt(r.levelSpreadDb, 1)
      << ",\"md\":" << fmt(r.modDepth, 3) << ",\"r\":" << jsonEscape(r.reason)
      << ",\"mp3\":" << (r.hasMp3 ? 1 : 0) << ",\"w\":" << (r.hasWav ? 1 : 0) << ",\"spg\":" << (r.hasSpg ? 1 : 0) << ",\"k\":" << (r.keep ? 1 : 0)
      << ",\"hf\":" << fmt(r.hfRatio, 2) << ",\"fl\":" << fmt(r.flatness, 2) << ",\"sf\":" << fmt(r.steadyFrac, 2)
      << ",\"dig\":" << jsonEscape(r.digClass) << ",\"bw\":" << fmt(r.bw6Hz >= 0 ? r.bw6Hz / 1000.0 : -1, 1) << ",\"vad\":" << fmt(r.vadFrac, 2) << ",\"vl\":" << r.vadLeadMs << ",\"vt\":" << r.vadTailMs << ",\"vp\":" << r.vadPauseMs << ",\"snr\":" << fmt(r.snrDb, 1)
      << ",\"rx\":" << jsonEscape(r.rx) << ",\"lb\":" << jsonEscape(r.label) << ",\"dbt\":" << (r.doubtful ? 1 : 0) << ",\"rv\":" << (r.ruleVoice ? 1 : 0)
      << ",\"sg\":" << jsonEscape(r.sigType) << ",\"sst\":" << jsonEscape(r.sigState) << ",\"ss\":" << jsonEscape(r.sigSource) << ",\"sn\":" << jsonEscape(r.sigNote) << "}";
    return o.str();
}

void floatArray(std::ostringstream& o, const std::vector<float>& v)
{
    o << '[';
    for (size_t i = 0; i < v.size(); ++i)
    {
        if (i) o << ',';
        o << fmt(v[i], 1);
    }
    o << ']';
}

int kindOf(const std::string& k)
{
    if (k == "voice") return 1;
    if (k == "other") return 2;
    if (k == "review") return 3;
    return 0;
}

const char* deviceTypes()
{
    return "[\"rtlsdr\",\"rtltcp\""
#if defined(HAS_AIRSPY)
           ",\"airspy\""
#endif
#if defined(HAS_AIRSPYHF)
           ",\"airspyhf\""
#endif
#if defined(HAS_SDRPLAY)
           ",\"sdrplay\""
#endif
#if defined(HAS_HACKRF)
           ",\"hackrf\""
#endif
#if defined(HAS_PLUTO)
           ",\"pluto\""
#endif
           ",\"wav\"]";
}

} // namespace

void App::setStoreRoots(const Config& c)
{
    dataset.configure((fs::path(c.datasetDir).is_absolute() ? fs::path(c.datasetDir) : fs::path(c.datasetDir)).string(), c.datasetQuarantineMb, c.datasetQuarantineDays);
    dataset.setMaxPerFreq(c.datasetMaxPerFreq);
    std::string imgRoot = (fs::path(c.recordingsDir) / "images").string();
    if (images.root() != imgRoot)
    {
        images.setRoot(imgRoot);
        images.load();
    }
}

bool App::startActive(std::string& err)
{
    std::string mode;
    {
        std::lock_guard<std::mutex> l2(cfgMtx);
        mode = cfg.runMode;
    }
    return mode == "satellite" ? startSat(err) : startScanner(err);
}

std::vector<HubSensor> App::hubSensors()
{
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    auto ents = quarantine.list();
    Config g;
    {
        std::lock_guard<std::mutex> lk(cfgMtx);
        g = cfg;
    }
    std::vector<HubSensor> out;
    std::lock_guard<std::mutex> lk(rxMtx);
    for (auto& r : rxs)
    {
        Scanner::Status s = r->sc->status();
        Config rc;
        std::string e;
        if (!g.forReceiver(r->name, rc, e)) rc = g;
        HubSensor h;
        h.sensorId = s.sensorId.empty() ? "abs_" + r->name : s.sensorId;
        h.receiver = r->name;
        h.device = s.device;
        h.hardwareProfile = !rc.hardwareProfile.empty() ? rc.hardwareProfile : rc.device == "rtlsdr" ? "rtlsdr" : rc.device == "sdrplay" ? "sdrplay" : rc.device;
        h.antenna = s.antenna;
        h.filter = s.filter;
        h.site = s.site.empty() ? g.site : s.site;
        h.independenceGroup = !rc.independenceGroup.empty() ? rc.independenceGroup : h.site.empty() ? "abs_station" : h.site;   // by default one antenna chain per site: not independent
        h.physicalDeviceId = !rc.deviceSerial.empty() ? rc.device + "_" + rc.deviceSerial : rc.device + "_" + std::to_string(rc.deviceIndex);
        h.gainDb = s.gainDb;
        h.ppm = s.ppm;
        h.converterMhz = s.converterMhz;
        h.fs = s.fs;
        float mx = 0;
        for (float v : s.windowJam) mx = std::max(mx, v);
        double lo = 1e18, hi = 0;
        for (auto& w : s.windows) { lo = std::min(lo, w.lo); hi = std::max(hi, w.hi); }
        const bool haveWin = !s.windows.empty();
        const double mid = haveWin ? (lo + hi) / 2 : 0;
        h.band = !haveWin ? "" : mid < 30e6 ? "HF" : mid < 300e6 ? "VHF" : mid < 1e9 ? "UHF" : "L-Band";
        h.loMhz = haveWin ? lo / 1e6 : 0;
        h.hiMhz = haveWin ? hi / 1e6 : 0;
        int paused = 0, nz = 0;
        std::ostringstream zs, zt, zsig;
        zs << '[';
        zt << '[';
        for (auto& en : ents)
        {
            bool in = false;
            for (auto& w : s.windows) in = in || (en.freqHz >= w.lo && en.freqHz <= w.hi);
            if (!in) continue;
            if (en.state != "NORMAL" && nz < 50)   // interference zones with their state, for the Hub (ACTIVE / PAUSED / CLEARED / WATCH)
            {
                zt << (nz ? "," : "") << "{\"freq_mhz\":" << fmt(en.freqHz / 1e6, 4) << ",\"radius_khz\":" << fmt(en.radiusHz / 1e3, 0)
                   << ",\"kind\":\"" << (en.radiusHz > 0 ? "neighbourhood" : "frequency") << "\",\"state\":\"" << en.state
                   << "\",\"state_changed_at\":\"" << HubReporter::isoTime(en.changedMs) << "\",\"level\":" << en.level
                   << ",\"left_s\":" << (en.untilMs > now ? (en.untilMs - now) / 1000 : 0) << '}';
                zsig << en.state[0] << en.changedMs << ';';
                ++nz;
            }
            if (en.untilMs <= now) continue;
            zs << (paused ? "," : "") << "{\"freq_mhz\":" << fmt(en.freqHz / 1e6, 4) << ",\"radius_khz\":" << fmt(en.radiusHz / 1e3, 0)
               << ",\"kind\":\"" << (en.radiusHz > 0 ? "neighbourhood" : "frequency") << "\",\"left_s\":" << (en.untilMs - now) / 1000 << '}';
            ++paused;
        }
        zs << ']';
        zt << ']';
        h.zonesJson = zt.str();
        h.zonesSig = zsig.str();
        h.silencedJson = zs.str();
        h.silenced = paused;
        const bool settling = s.running && ((s.gainChangedMs && now - s.gainChangedMs < 60000) || now - s.startedMs < 30000);
        h.overloadRecent = s.lastOverloadMs && now - s.lastOverloadMs < 60000;
        h.coincidence = quarantine.coincidenceRecent(r->name, 300000);
        h.running = s.running;
        if (mx >= 6.0f) h.reasons.push_back("noise_shelf");
        if (s.gainLevel > 0) h.reasons.push_back("gain_reduced");
        if (s.overloadsLastMin >= (uint64_t)s.overloadsThreshold) h.reasons.push_back("overloads");
        if (h.coincidence) h.reasons.push_back("wideband_coincidence");
        if (paused) h.reasons.push_back("silenced_frequencies");
        h.validity = !s.running || !s.error.empty() ? "invalid" : settling ? "degraded" : "valid";
        h.state = h.validity != "valid" ? "unknown" : h.reasons.empty() ? "normal" : "suspected";
        h.score = h.validity == "invalid" ? 0.0 : settling ? 0.15 : h.overloadRecent ? 0.6 : 1.0;
        h.notes = !s.running ? "not_running" : settling ? ((s.gainChangedMs && now - s.gainChangedMs < 60000) ? "gain_settling" : "starting") : h.overloadRecent ? "overloads_recent" : "";
        h.gainNote = s.gainText;
        h.gainLevel = s.gainLevel;
        h.jam = s.jamDb;
        h.jamMax = mx;
        h.clipPct = s.clipRatio < 0 ? -1 : s.clipRatio * 100.0;
        h.overloadsTotal = s.overloads;
        h.overloadsMin = s.overloadsLastMin;
        char prof[200];
        std::snprintf(prof, sizeof prof, "g%s_ppm%s_conv%s_%s_%s", s.gainDb < 0 ? "auto" : fmt(s.gainDb, 1).c_str(), fmt(s.ppm, 0).c_str(), fmt(s.converterMhz, 3).c_str(),
                      s.antenna.empty() ? "noant" : s.antenna.c_str(), s.filter.empty() ? "nofilter" : s.filter.c_str());
        h.calibration = prof;
        for (char& ch : h.calibration)
            if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '.' || ch == '-')) ch = '_';
        out.push_back(h);
    }
    return out;
}

void App::applyLists(const Config& c)
{
    registry.setDir(c.listsDir);
    registry.setActive(c.activeLists);
    telegram.configure(c);
    hub.configure(c);
    quarantine.configure(c);
    icecast.configure(c);
    exporter.configure(c);
    adsb.configure(c);
    std::string e;
    if (!registry.reload(e)) logWrite("[lists] %s", e.c_str());
}

Scanner* App::scannerFor(const std::string& name)
{
    std::lock_guard<std::mutex> lk(rxMtx);
    for (auto& r : rxs)
        if (name.empty() || r->name == name) return r->sc.get();
    return nullptr;
}

std::string App::firstReceiver()
{
    std::lock_guard<std::mutex> lk(rxMtx);
    return rxs.empty() ? "" : rxs.front()->name;
}

// Makes the receiver set match the config; scanners of removed receivers are stopped,
// the others keep running.
void App::refreshReceivers(const Config& c)
{
    App& a = *this;
    std::lock_guard<std::mutex> lk(a.rxMtx);
    auto names = c.receiverNames();
    std::vector<std::unique_ptr<App::Receiver>> next;
    for (auto& n : names)
    {
        std::unique_ptr<App::Receiver> keep;
        for (auto& r : a.rxs)
            if (r && r->name == n) { keep = std::move(r); break; }
        if (!keep)
        {
            keep = std::make_unique<App::Receiver>();
            keep->name = n;
            keep->sc = std::make_unique<Scanner>(a.store, a.registry);
            keep->sc->setLiveSink(&a.icecast);
            keep->sc->setQuarantine(&a.quarantine);
            keep->sc->setDataset(&a.dataset);
        }
        next.push_back(std::move(keep));
    }
    for (auto& r : a.rxs)
        if (r) r->sc->stop();   // whatever is left in the old vector was removed
    a.rxs = std::move(next);
}

bool App::startScanner(std::string& err)
{
    std::lock_guard<std::mutex> lk(ctlMtx);
    Config c;
    {
        std::lock_guard<std::mutex> l2(cfgMtx);
        c = cfg;
    }
    sat.stop();
    store.setRoot(c.recordingsDir);
    setStoreRoots(c);
    applyLists(c);
    refreshReceivers(c);
    int ok = 0, total = 0;
    std::string errs;
    std::vector<Receiver*> list;
    {
        std::lock_guard<std::mutex> l3(rxMtx);
        for (auto& r : rxs) list.push_back(r.get());
    }
    for (auto* r : list)
    {
        ++total;
        Config ec;
        std::string e;
        if (!c.forReceiver(r->name, ec, e) || !r->sc->start(ec, e))
        {
            r->error = e;
            errs += (errs.empty() ? "" : "; ") + (total > 1 || list.size() > 1 ? r->name + ": " : std::string()) + e;
        }
        else
        {
            r->error.clear();
            ++ok;
        }
    }
    err = errs;
    return ok > 0 || total == 0;
}

bool App::startReceiver(const std::string& name, std::string& err)
{
    std::lock_guard<std::mutex> lk(ctlMtx);
    Config c;
    {
        std::lock_guard<std::mutex> l2(cfgMtx);
        c = cfg;
    }
    sat.stop();
    store.setRoot(c.recordingsDir);
    setStoreRoots(c);
    applyLists(c);
    refreshReceivers(c);
    {
        std::lock_guard<std::mutex> l3(rxMtx);
        bool known = false;
        for (auto& r : rxs) known |= r->name == name;
        if (!known) { err = "no such receiver: " + name; return false; }
    }
    Config ec;
    if (!c.forReceiver(name, ec, err)) return false;
    Scanner* sc = scannerFor(name);
    bool ok = sc && sc->start(ec, err);
    std::lock_guard<std::mutex> l3(rxMtx);
    for (auto& r : rxs)
        if (r->name == name) r->error = ok ? "" : err;
    return ok;
}

void App::stopReceiver(const std::string& name)
{
    std::lock_guard<std::mutex> lk(ctlMtx);
    if (Scanner* sc = scannerFor(name)) sc->stop();
}

bool App::startSat(std::string& err)
{
    std::lock_guard<std::mutex> lk(ctlMtx);
    Config c;
    {
        std::lock_guard<std::mutex> l2(cfgMtx);
        c = cfg;
    }
    {
        std::lock_guard<std::mutex> l3(rxMtx);
        for (auto& r : rxs) r->sc->stop();
    }
    setStoreRoots(c);
    return sat.start(c, err);
}

void App::stopAll()
{
    std::lock_guard<std::mutex> lk(ctlMtx);
    {
        std::lock_guard<std::mutex> l3(rxMtx);
        for (auto& r : rxs) r->sc->stop();
    }
    sat.stop();
}

std::string App::runMode()
{
    std::lock_guard<std::mutex> lk(cfgMtx);
    return cfg.runMode;
}

HttpResponse App::routeSat(const HttpRequest& req)
{
    const std::string& p = req.path;
    const bool post = req.method == "POST";

    if (p == "/api/sat/status")
    {
        SatReceiver::Status s = sat.status();
        std::ostringstream o;
        o << "{\"running\":" << (s.running ? 1 : 0) << ",\"error\":" << jsonEscape(s.error)
          << ",\"mode\":" << jsonEscape(s.mode) << ",\"variant\":" << jsonEscape(s.variant)
          << ",\"device\":" << jsonEscape(s.device) << ",\"freq\":" << fmt(s.freqHz, 0)
          << ",\"fs\":" << fmt(s.fs, 0) << ",\"chRate\":" << fmt(s.chRate, 0)
          << ",\"level\":" << fmt(s.levelDb, 1) << ",\"started\":" << s.startedMs
          << ",\"drops\":" << s.drops << ",\"fileDone\":" << (s.fileDone ? 1 : 0)
          << ",\"sstvBusy\":" << (s.sstvBusy ? 1 : 0) << ",\"sstvMode\":" << jsonEscape(s.sstvMode)
          << ",\"sstvRows\":" << s.sstvRows << ",\"sstvTotal\":" << s.sstvTotal << ",\"tone\":" << fmt(s.tone, 0)
          << ",\"carrier\":" << (s.carrier ? 1 : 0) << ",\"lockQ\":" << fmt(s.lockQ, 2)
          << ",\"offset\":" << fmt(s.offsetHz, 0) << ",\"viterbi\":" << (s.viterbi ? 1 : 0)
          << ",\"ber\":" << fmt(s.ber, 3) << ",\"frameSync\":" << (s.frameSync ? 1 : 0)
          << ",\"frames\":" << s.frames << ",\"framesBad\":" << s.framesBad << ",\"packets\":" << s.packets
          << ",\"rows\":" << s.rows << ",\"passActive\":" << (s.passActive ? 1 : 0)
          << ",\"passStart\":" << s.passStartMs << ",\"channels\":[";
        for (size_t i = 0; i < s.channels.size(); ++i) o << (i ? "," : "") << s.channels[i];
        o << "],\"const\":[";
        for (size_t i = 0; i < s.constellation.size(); ++i)
            o << (i ? "," : "") << fmt(s.constellation[i].real(), 2) << ',' << fmt(s.constellation[i].imag(), 2);
        o << "],\"saved\":" << s.imagesSaved << ",\"live\":" << s.liveVersion
          << ",\"runMode\":" << jsonEscape(runMode()) << '}';
        return HttpResponse::json(o.str());
    }

    if (p == "/api/sat/live.png")
    {
        std::string png = sat.livePng();
        if (png.empty()) return HttpResponse::text(404, "no picture in progress");
        HttpResponse r;
        r.contentType = "image/png";
        r.body = std::move(png);
        r.headers["Cache-Control"] = "no-store";
        return r;
    }

    // Start the satellite receiver: form fields sat_mode, sat_freq_mhz, sat_lrpt_variant.
    if (p == "/api/sat/start" && post)
    {
        std::string err;
        auto form = req.form();
        form["run_mode"] = "satellite";
        Config c;
        {
            std::lock_guard<std::mutex> lk(cfgMtx);
            c = cfg;
        }
        if (!c.fromMap(form, err)) return HttpResponse::json("{\"ok\":0,\"error\":" + jsonEscape(err) + "}", 400);
        {
            std::lock_guard<std::mutex> lk(cfgMtx);
            cfg = c;
            if (!cfg.save(cfgPath)) logWrite("[api] cannot save %s", cfgPath.c_str());
        }
        bool ok = startSat(err);
        return HttpResponse::json(std::string("{\"ok\":") + (ok ? "1" : "0") + ",\"error\":" + jsonEscape(err) + "}");
    }

    // Stop the satellite receiver and go back to scanning the airband.
    if (p == "/api/sat/stop" && post)
    {
        {
            std::lock_guard<std::mutex> lk(cfgMtx);
            cfg.runMode = "scanner";
            if (!cfg.save(cfgPath)) logWrite("[api] cannot save %s", cfgPath.c_str());
        }
        std::string err;
        bool ok = req.q("scan", "1") == "1" ? startScanner(err) : (stopAll(), true);
        return HttpResponse::json(std::string("{\"ok\":") + (ok ? "1" : "0") + ",\"error\":" + jsonEscape(err) + "}");
    }

    if (p == "/api/images")
    {
        int total = 0;
        auto items = images.list(req.q("kind", ""), std::max(0, std::atoi(req.q("offset", "0").c_str())),
                                 std::clamp(std::atoi(req.q("limit", "40").c_str()), 1, 500), total);
        std::ostringstream o;
        o << "{\"total\":" << total << ",\"version\":" << images.version() << ",\"items\":[";
        for (size_t i = 0; i < items.size(); ++i)
        {
            auto& r = items[i];
            o << (i ? "," : "") << "{\"id\":" << jsonEscape(r.id) << ",\"kind\":" << jsonEscape(r.kind)
              << ",\"mode\":" << jsonEscape(r.mode) << ",\"t\":" << r.startMs << ",\"end\":" << r.endMs
              << ",\"f\":" << fmt(r.freqHz, 0) << ",\"w\":" << r.w << ",\"h\":" << r.h
              << ",\"complete\":" << (r.complete ? 1 : 0) << ",\"note\":" << jsonEscape(r.note) << ",\"files\":[";
            for (size_t k = 0; k < r.files.size(); ++k) o << (k ? "," : "") << jsonEscape(r.files[k]);
            o << "]}";
        }
        o << "]}";
        return HttpResponse::json(o.str());
    }

    // /api/img/<id>/delete
    if (p.rfind("/api/img/", 0) == 0 && post)
    {
        std::string rest = p.substr(9);
        size_t sl = rest.find('/');
        if (sl == std::string::npos || rest.substr(sl + 1) != "delete") return HttpResponse::text(404, "not found");
        bool ok = images.remove(rest.substr(0, sl));
        return HttpResponse::json(std::string("{\"ok\":") + (ok ? "1" : "0") + "}", ok ? 200 : 404);
    }

    return HttpResponse::text(404, "not found");
}

HttpResponse App::route(const HttpRequest& req)
{
    const std::string& p = req.path;
    const bool post = req.method == "POST";

    if (p == "/" || p == "/index.html")
    {
        HttpResponse r;
        r.contentType = "text/html; charset=utf-8";
        r.staticData = kUiHtml;
        r.staticSize = kUiHtmlSize;
        return r;
    }

    // ---- Dataset export (manual, stage 5): ZIP of the human-confirmed clips ----
    if (p == "/api/dataset/export" && post)
    {
        const std::string dir = dataset.stats().dir;
        if (dir.empty()) return HttpResponse::json("{\"ok\":0,\"error\":\"dataset directory is not configured\"}", 400);
        const int64_t now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        char nb[64];
        std::time_t tt = (std::time_t)now;
        std::tm tmv{};
#ifdef _WIN32
        gmtime_s(&tmv, &tt);
#else
        gmtime_r(&tt, &tmv);
#endif
        std::strftime(nb, sizeof(nb), "airbandscan_dataset_%Y%m%d-%H%M%S.zip", &tmv);
        const std::filesystem::path ed = std::filesystem::path(dir) / "export";
        auto r = dataset.exportZip((ed / nb).string(), false);
        if (!r.error.empty()) return HttpResponse::json("{\"ok\":0,\"error\":" + jsonEscape(r.error) + ",\"skipped\":" + std::to_string(r.skipped) + "}", 409);
        std::vector<std::filesystem::path> old;   // keep the last three exports only
        std::error_code ec;
        for (auto& e : std::filesystem::directory_iterator(ed, ec))
            if (e.path().extension() == ".zip") old.push_back(e.path());
        std::sort(old.begin(), old.end());
        while (old.size() > 3) { std::filesystem::remove(old.front(), ec); old.erase(old.begin()); }
        return HttpResponse::json("{\"ok\":1,\"samples\":" + std::to_string(r.samples) + ",\"skipped\":" + std::to_string(r.skipped) + ",\"bytes\":" + std::to_string(r.bytes) + ",\"url\":" + jsonEscape(std::string("/dataset/export/") + nb) + "}");
    }
    if (p.rfind("/dataset/export/", 0) == 0)
    {
        const std::string name = p.substr(16);
        bool okName = name.size() > 4 && name.size() < 80 && name.compare(name.size() - 4, 4, ".zip") == 0 && name.rfind("airbandscan_dataset_", 0) == 0;
        for (char ch : name) if (!(std::isalnum((unsigned char)ch) || ch == '_' || ch == '-' || ch == '.')) okName = false;
        const std::string dir = dataset.stats().dir;
        if (!okName || dir.empty()) return HttpResponse::text(404, "not found");
        const std::filesystem::path f = std::filesystem::path(dir) / "export" / name;
        std::error_code ec;
        if (!std::filesystem::exists(f, ec)) return HttpResponse::text(404, "not found");
        HttpResponse r;
        r.contentType = "application/zip";
        r.filePath = f.string();
        r.downloadName = name;
        return r;
    }

    // ---- Recording files: /rec/<id>.<wav|mp3|spg|peaks> ----
    if (p.rfind("/rec/", 0) == 0)
    {
        std::string name = p.substr(5);
        size_t dot = name.rfind('.');
        if (dot == std::string::npos) return HttpResponse::text(404, "not found");
        std::string id = name.substr(0, dot), ext = name.substr(dot);
        if (ext == ".peaks")
        {
            // Waveform thumbnail: 220 peak levels (0-255), so the page never fetches whole WAVs
            std::string peaks;
            const std::string pk = store.path(id, ".peaks");
            if (!pk.empty())
                if (std::ifstream f(pk, std::ios::binary); f) peaks.assign(std::istreambuf_iterator<char>(f), {});
            if (peaks.size() != 220)
            {
                std::string path = store.path(id, ".wav");
                std::vector<int16_t> pcm;
                int rate = 0;
                if (path.empty() || !readWav16(path, pcm, rate)) return HttpResponse::text(404, "not found");
                peaks = RecordingStore::peaksOf(pcm);
            }
            HttpResponse r;
            r.contentType = "application/octet-stream";
            r.body = std::move(peaks);
            return r;
        }
        if (ext != ".wav" && ext != ".mp3" && ext != ".spg") return HttpResponse::text(404, "not found");
        if (ext == ".mp3")
        {
            int kbps;
            {
                std::lock_guard<std::mutex> lk(cfgMtx);
                kbps = cfg.mp3Bitrate;
            }
            std::string err;
            if (!store.ensureMp3(id, kbps, err)) return HttpResponse::text(500, "MP3 encoding failed: " + err);
        }
        std::string path = store.path(id, ext.c_str());
        if (path.empty() || !fs::exists(path)) return HttpResponse::text(404, "not found");
        HttpResponse r;
        r.filePath = path;
        r.contentType = ext == ".wav" ? "audio/wav" : ext == ".mp3" ? "audio/mpeg" : "application/octet-stream";
        if (req.q("dl") == "1")
        {
            RecordingInfo info;
            std::string nice = id;
            if (store.get(id, info))
                nice = id.substr(0, 15) + "_" + fmt(info.freqHz / 1e6, 3) + "MHz";
            r.downloadName = nice + ext;
        }
        return r;
    }

    // ---- Satellite images: /img/<id>[_thumb|_chN].png ----
    if (p.rfind("/img/", 0) == 0)
    {
        std::string path = images.file(p.substr(5));
        if (path.empty() || !fs::exists(path)) return HttpResponse::text(404, "not found");
        HttpResponse r;
        r.filePath = path;
        r.contentType = "image/png";
        if (req.q("dl") == "1") r.downloadName = p.substr(5);
        return r;
    }

    if (p != "/metrics" && p.rfind("/api/", 0) != 0) return HttpResponse::text(404, "not found");

    if (p.rfind("/api/sat", 0) == 0 || p.rfind("/api/images", 0) == 0 || p.rfind("/api/img/", 0) == 0)
        return routeSat(req);

    if (p == "/api/status")
    {
        // All receivers, plus the full detail of the selected one (?rx=NAME, default the first).
        std::vector<std::pair<std::string, Scanner::Status>> all;
        {
            std::lock_guard<std::mutex> lk(rxMtx);
            for (auto& r : rxs)
            {
                Scanner::Status st = r->sc->status();
                if (!r->error.empty() && st.error.empty()) st.error = r->error;
                all.push_back({r->name, std::move(st)});
            }
        }
        std::string want = req.q("rx", "");
        Scanner::Status s;
        std::string selName;
        bool anyRun = false, haveSel = false;
        std::string firstErr;
        for (auto& [n, st] : all)
        {
            anyRun |= st.running;
            if (firstErr.empty() && !st.error.empty() && !st.running) firstErr = (all.size() > 1 ? n + ": " : "") + st.error;
            if (!haveSel && (want.empty() || want == n)) { s = st; selName = n; haveSel = true; }
        }
        std::ostringstream rxj;
        rxj << '[';
        {
            bool f1 = true;
            for (auto& [n, st] : all)
            {
                if (!f1) rxj << ',';
                f1 = false;
                rxj << "{\"name\":" << jsonEscape(n) << ",\"running\":" << (st.running ? 1 : 0)
                    << ",\"error\":" << jsonEscape(st.error) << ",\"device\":" << jsonEscape(st.device)
                    << ",\"fs\":" << fmt(st.fs, 0) << ",\"detections\":" << st.detections
                    << ",\"windows\":" << st.windows.size() << ",\"window\":" << st.windowIdx << ",\"live\":[";
                for (size_t i = 0; i < st.live.size(); ++i)
                {
                    auto& l = st.live[i];
                    if (i) rxj << ',';
                    rxj << "{\"f\":" << fmt(l.freqHz, 1) << ",\"t\":" << l.startMs << ",\"rel\":" << fmt(l.relDb, 1)
                        << ",\"a\":" << fmt(l.audio, 3) << '}';
                }
                rxj << "]}";
            }
        }
        rxj << ']';
        int nv = 0, no = 0, nr = 0;
        store.counts(nv, no, nr);
        std::ostringstream o;
        o << "{\"version\":" << jsonEscape(AIRBANDSCAN_VERSION) << ",\"receivers\":" << rxj.str()
          << ",\"rx\":" << jsonEscape(selName)
          << ",\"running\":" << (anyRun ? 1 : 0) << ",\"error\":" << jsonEscape(firstErr)
          << ",\"device\":" << jsonEscape(s.device) << ",\"fs\":" << fmt(s.fs, 0)
          << ",\"center\":" << fmt(s.centerHz, 0) << ",\"binHz\":" << fmt(s.binHz, 1)
          << ",\"window\":" << s.windowIdx << ",\"windows\":[";
        for (size_t i = 0; i < s.windows.size(); ++i)
        {
            if (i) o << ',';
            o << "{\"lo\":" << fmt(s.windows[i].lo, 0) << ",\"hi\":" << fmt(s.windows[i].hi, 0)
              << ",\"ready\":" << (i < s.windowReady.size() && s.windowReady[i] ? 1 : 0) << '}';
        }
        o << "],\"live\":[";
        for (size_t i = 0; i < s.live.size(); ++i)
        {
            auto& l = s.live[i];
            if (i) o << ',';
            o << "{\"id\":" << l.id << ",\"f\":" << fmt(l.freqHz, 1) << ",\"t\":" << l.startMs
              << ",\"rel\":" << fmt(l.relDb, 1) << ",\"a\":" << fmt(l.audio, 3) << '}';
        }
        o << "],\"drops\":" << s.drops << ",\"detections\":" << s.detections
          << ",\"fps\":" << fmt(s.framesPerSec, 1) << ",\"started\":" << s.startedMs
          << ",\"storeBytes\":" << store.totalBytes()
          << ",\"voiceCount\":" << nv << ",\"otherCount\":" << no << ",\"reviewCount\":" << nr
          << ",\"storeVersion\":" << store.version()
          << ",\"runMode\":" << jsonEscape(runMode()) << ",\"satRunning\":" << (sat.running() ? 1 : 0)
          << ",\"imageCount\":" << images.count() << ",\"imagesVersion\":" << images.version()
          << ",\"mp3\":" << jsonEscape(mp3Backend()) << '}';
        return HttpResponse::json(o.str());
    }

    if (p == "/api/spectrum")
    {
        Scanner* sc = scannerFor(req.q("rx", ""));
        if (!sc) return HttpResponse::text(404, "no such receiver");
        Scanner::Spectrum sp = sc->spectrum();
        std::ostringstream o;
        o << "{\"valid\":" << (sp.valid ? 1 : 0) << ",\"window\":" << sp.windowIdx
          << ",\"lo\":" << fmt(sp.lo, 0) << ",\"hi\":" << fmt(sp.hi, 0) << ",\"center\":" << fmt(sp.centerHz, 0)
          << ",\"start\":" << fmt(sp.startLevel, 1) << ",\"stop\":" << fmt(sp.stopLevel, 1) << ",\"db\":";
        floatArray(o, sp.db);
        o << ",\"noise\":";
        floatArray(o, sp.noise);
        o << '}';
        return HttpResponse::json(o.str());
    }

    if (p == "/api/history")
    {
        Scanner::History h;
        Scanner* sc = scannerFor(req.q("rx", ""));
        if (!sc || !sc->history(std::atoi(req.q("w", "0").c_str()), h)) return HttpResponse::text(404, "no such window");
        // Binary: u32 cols, u32 rows, f64 lo, f64 hi, f64 time[rows], u8 cells[rows*cols]
        uint32_t cols = (uint32_t)h.cols, rows = (uint32_t)h.timeMs.size();
        std::string b;
        b.append((const char*)&cols, 4);
        b.append((const char*)&rows, 4);
        b.append((const char*)&h.lo, 8);
        b.append((const char*)&h.hi, 8);
        for (int64_t t : h.timeMs) { double d = (double)t; b.append((const char*)&d, 8); }
        b.append((const char*)h.cells.data(), h.cells.size());
        HttpResponse r;
        r.contentType = "application/octet-stream";
        r.body = std::move(b);
        return r;
    }

    if (p == "/api/recordings")
    {
        RecordingStore::Query q;
        q.kind = kindOf(req.q("kind", "voice"));
        q.offset = std::max(0, std::atoi(req.q("offset", "0").c_str()));
        q.limit = std::clamp(std::atoi(req.q("limit", "50").c_str()), 1, 1000);
        q.freqHz = std::atof(req.q("freq", "0").c_str()) * 1e6;
        q.day = req.q("day", "");
        q.sort = req.q("sort", "") == "score" ? 1 : 0;
        int total = 0;
        auto items = store.list(q, total);
        std::ostringstream o;
        o << "{\"total\":" << total << ",\"version\":" << store.version() << ",\"items\":[";
        for (size_t i = 0; i < items.size(); ++i)
        {
            if (i) o << ',';
            o << recJson(items[i]);
        }
        o << "]}";
        return HttpResponse::json(o.str());
    }

    if (p == "/api/signal_types")
    {
        std::ostringstream o;
        int n = 0;
        const sigtypes::Type* t = sigtypes::all(n);
        o << "{\"types\":[";
        for (int i = 0; i < n; ++i) o << (i ? "," : "") << "{\"id\":" << jsonEscape(t[i].id) << ",\"family\":" << jsonEscape(t[i].family) << ",\"label\":" << jsonEscape(t[i].label) << "}";
        o << "],\"sources\":[";
        int m = 0;
        const char* const* s = sigtypes::sources(m);
        for (int i = 0; i < m; ++i) o << (i ? "," : "") << jsonEscape(s[i]);
        o << "]}";
        return HttpResponse::json(o.str());
    }

    if (p == "/api/frequencies")
    {
        auto fr = store.frequencies(kindOf(req.q("kind", "voice")));
        std::ostringstream o;
        o << '[';
        for (size_t i = 0; i < fr.size(); ++i)
        {
            if (i) o << ',';
            o << "{\"f\":" << fmt(fr[i].first, 0) << ",\"n\":" << fr[i].second << '}';
        }
        o << ']';
        return HttpResponse::json(o.str());
    }

    // Prometheus text exposition format.
    if (p == "/metrics")
    {
        auto esc = [](const std::string& v)
        {
            std::string o;
            for (char ch : v)
            {
                if (ch == '\\' || ch == '"') o += '\\';
                if (ch == '\n') { o += "\\n"; continue; }
                o += ch;
            }
            return o;
        };
        std::ostringstream o;
        auto head = [&](const char* name, const char* type, const char* help)
        { o << "# HELP " << name << ' ' << help << "\n# TYPE " << name << ' ' << type << '\n'; };
        head("airbandscan_info", "gauge", "Program version.");
        o << "airbandscan_info{version=\"" << esc(AIRBANDSCAN_VERSION) << "\"} 1\n";

        std::vector<std::pair<std::string, Scanner::Status>> all;
        {
            std::lock_guard<std::mutex> lk(rxMtx);
            for (auto& r : rxs) all.push_back({r->name, r->sc->status()});
        }
        const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::system_clock::now().time_since_epoch()).count();
        head("airbandscan_receiver_up", "gauge", "1 while the receiver is scanning.");
        for (auto& [n, s] : all) o << "airbandscan_receiver_up{receiver=\"" << esc(n) << "\",device=\"" << esc(s.device) << "\"} " << (s.running ? 1 : 0) << '\n';
        head("airbandscan_jam_db", "gauge", "Noise shelf above the learned floor while scanning (anti-jam), worst window.");
        for (auto& [n, s] : all)
        {
            float mx = 0;
            for (float v : s.windowJam) mx = std::max(mx, v);
            o << "airbandscan_jam_db{receiver=\"" << esc(n) << "\"} " << fmt(mx, 1) << '\n';
        }
        head("airbandscan_antijam_gain_level", "gauge", "Steps the anti-jam gain guard has taken the gain down (0 = configured gain).");
        for (auto& [n, s] : all) o << "airbandscan_antijam_gain_level{receiver=\"" << esc(n) << "\"} " << s.gainLevel << '\n';
        head("airbandscan_sdr_clip_ratio", "gauge", "Share of samples at the converter limits (RTL-SDR; smoothed). Above about 0.002 the input is overloaded.");
        for (auto& [n, s] : all)
            if (s.clipRatio >= 0) o << "airbandscan_sdr_clip_ratio{receiver=\"" << esc(n) << "\"} " << fmt(s.clipRatio, 5) << '\n';
        head("airbandscan_noise_floor_dbfs", "gauge", "Learned noise floor: power in a 25 kHz channel, dBFS (median over the learned windows). Depends on gain: compare one receiver with antenna and with a 50 ohm load.");
        for (auto& [n, s] : all)
            if (s.noiseDbfs > -900) o << "airbandscan_noise_floor_dbfs{receiver=\"" << esc(n) << "\"} " << fmt(s.noiseDbfs, 1) << '\n';
        head("airbandscan_sdr_overloads_total", "counter", "Overload events: SDRplay reports, or RTL-SDR blocks with 0.2 % clipped samples.");
        for (auto& [n, s] : all) o << "airbandscan_sdr_overloads_total{receiver=\"" << esc(n) << "\"} " << s.overloads << '\n';
        {
            int paused = 0;
            const int64_t t = nowMs;
            for (auto& e : quarantine.list()) paused += e.untilMs > t;
            head("airbandscan_quarantined_frequencies", "gauge", "Frequencies silenced by the quarantine now.");
            o << "airbandscan_quarantined_frequencies " << paused << '\n';
        }
        head("airbandscan_receiver_sample_rate_hz", "gauge", "Sample rate of the running receiver.");
        for (auto& [n, s] : all) o << "airbandscan_receiver_sample_rate_hz{receiver=\"" << esc(n) << "\"} " << fmt(s.running ? s.fs : 0, 0) << '\n';
        head("airbandscan_receiver_uptime_seconds", "gauge", "Seconds since the receiver was started.");
        for (auto& [n, s] : all) o << "airbandscan_receiver_uptime_seconds{receiver=\"" << esc(n) << "\"} " << (s.running && s.startedMs ? (nowMs - s.startedMs) / 1000 : 0) << '\n';
        head("airbandscan_receiver_detections_total", "counter", "Transmissions detected since the receiver was started.");
        for (auto& [n, s] : all) o << "airbandscan_receiver_detections_total{receiver=\"" << esc(n) << "\"} " << s.detections << '\n';
        head("airbandscan_receiver_dropped_blocks_total", "counter", "Sample blocks dropped because processing fell behind.");
        for (auto& [n, s] : all) o << "airbandscan_receiver_dropped_blocks_total{receiver=\"" << esc(n) << "\"} " << s.drops << '\n';
        head("airbandscan_receiver_active_calls", "gauge", "Transmissions being recorded right now.");
        for (auto& [n, s] : all) o << "airbandscan_receiver_active_calls{receiver=\"" << esc(n) << "\"} " << s.live.size() << '\n';
        head("airbandscan_receiver_frames_per_second", "gauge", "Spectrum frames processed per second.");
        for (auto& [n, s] : all) o << "airbandscan_receiver_frames_per_second{receiver=\"" << esc(n) << "\"} " << fmt(s.framesPerSec, 2) << '\n';

        auto by = store.byReceiver();
        head("airbandscan_recordings", "gauge", "Recordings in the store now, by class.");
        for (auto& [rx, c] : by)
        {
            o << "airbandscan_recordings{receiver=\"" << esc(rx) << "\",class=\"voice\"} " << c.voice << '\n';
            o << "airbandscan_recordings{receiver=\"" << esc(rx) << "\",class=\"doubtful\"} " << c.doubtful << '\n';
            o << "airbandscan_recordings{receiver=\"" << esc(rx) << "\",class=\"other\"} " << c.other << '\n';
        }
        head("airbandscan_speech_snr_db", "gauge", "Mean speech SNR (dB) of the voice recordings of the last hour, per receiver.");
        for (auto& [rx, e] : store.snrByReceiver(nowMs - 3600000LL)) o << "airbandscan_speech_snr_db{receiver=\"" << esc(rx) << "\"} " << fmt(e.first, 1) << '\n';
        head("airbandscan_recordings_added_total", "counter", "Recordings saved since the program started, by class.");
        for (auto& [rx, c] : by)
        {
            o << "airbandscan_recordings_added_total{receiver=\"" << esc(rx) << "\",class=\"voice\"} " << c.addedVoice << '\n';
            o << "airbandscan_recordings_added_total{receiver=\"" << esc(rx) << "\",class=\"doubtful\"} " << c.addedDoubtful << '\n';
            o << "airbandscan_recordings_added_total{receiver=\"" << esc(rx) << "\",class=\"other\"} " << c.addedOther << '\n';
        }
        {
            auto t = telegram.stats();
            head("airbandscan_telegram_sent_total", "counter", "Calls sent to Telegram.");
            o << "airbandscan_telegram_sent_total " << t.sent << '\n';
            head("airbandscan_telegram_failed_total", "counter", "Telegram sends that failed.");
            o << "airbandscan_telegram_failed_total " << t.failed << '\n';
            head("airbandscan_telegram_skipped_total", "counter", "Calls not sent because of the per-minute limit.");
            o << "airbandscan_telegram_skipped_total " << t.skipped << '\n';
        }
        {
            auto t = icecast.stats();
            head("airbandscan_icecast_connected", "gauge", "Icecast mounts with a live connection.");
            o << "airbandscan_icecast_connected " << t.connected << '\n';
            head("airbandscan_icecast_bytes_total", "counter", "MP3 bytes sent to Icecast.");
            o << "airbandscan_icecast_bytes_total " << t.bytes << '\n';
            head("airbandscan_icecast_reconnects_total", "counter", "Lost Icecast connections.");
            o << "airbandscan_icecast_reconnects_total " << t.reconnects << '\n';
        }
        {
            head("airbandscan_export_runs_total", "counter", "Export runs per profile.");
            auto ex = exporter.status();
            for (auto& x : ex) o << "airbandscan_export_runs_total{profile=\"" << x.name << "\"} " << x.runs << '\n';
            head("airbandscan_export_failures_total", "counter", "Failed export runs per profile.");
            for (auto& x : ex) o << "airbandscan_export_failures_total{profile=\"" << x.name << "\"} " << x.failures << '\n';
            head("airbandscan_export_last_success_timestamp_seconds", "gauge", "Unix time of the last successful export per profile.");
            for (auto& x : ex) o << "airbandscan_export_last_success_timestamp_seconds{profile=\"" << x.name << "\"} " << x.lastRunMs / 1000 << '\n';
        }
        if (adsb.enabled())
        {
            AdsbSnapshot s = adsb.snapshot();
            head("airbandscan_adsb_up", "gauge", "1 when the ADS-B decoder output was read successfully.");
            o << "airbandscan_adsb_up " << (s.ok ? 1 : 0) << '\n';
            head("airbandscan_adsb_aircraft", "gauge", "Aircraft currently tracked by the ADS-B decoder.");
            o << "airbandscan_adsb_aircraft " << s.aircraft.size() << '\n';
            head("airbandscan_adsb_aircraft_with_position", "gauge", "Tracked aircraft with a decoded position.");
            o << "airbandscan_adsb_aircraft_with_position " << s.withPos << '\n';
            head("airbandscan_adsb_max_range_km", "gauge", "Longest distance of an aircraft with a position since local midnight.");
            o << "airbandscan_adsb_max_range_km " << s.maxRangeTodayKm << '\n';
            head("airbandscan_adsb_messages_total", "counter", "Messages decoded (counter of the external decoder).");
            o << "airbandscan_adsb_messages_total " << s.messagesTotal << '\n';
        }
        head("airbandscan_storage_bytes", "gauge", "Disk space used by recordings.");
        o << "airbandscan_storage_bytes " << store.totalBytes() << '\n';

        // Busiest frequencies only: a label per frequency would blow up the series count.
        auto tab = store.freqTable();
        std::sort(tab.begin(), tab.end(), [](const RecordingStore::FreqStat& a, const RecordingStore::FreqStat& b)
                  { return a.voice + a.doubtful + a.other > b.voice + b.doubtful + b.other; });
        if (tab.size() > 30) tab.resize(30);
        head("airbandscan_frequency_recordings", "gauge", "Recordings on the 30 busiest frequencies, by class.");
        for (auto& s : tab)
            for (auto [cls, n] : {std::pair<const char*, int>{"voice", s.voice}, {"doubtful", s.doubtful}, {"other", s.other}})
                o << "airbandscan_frequency_recordings{freq_mhz=\"" << fmt(s.freqHz / 1e6, 4) << "\",class=\"" << cls << "\"} " << n << '\n';

        HttpResponse r;
        r.contentType = "text/plain; version=0.0.4; charset=utf-8";
        r.body = o.str();
        return r;
    }

    if (p == "/api/days")
    {
        auto d = store.days(kindOf(req.q("kind", "voice")));
        std::ostringstream o;
        o << '[';
        for (size_t i = 0; i < d.size(); ++i)
        {
            if (i) o << ',';
            o << "{\"d\":" << jsonEscape(d[i].first) << ",\"n\":" << d[i].second << '}';
        }
        o << ']';
        return HttpResponse::json(o.str());
    }

    // One row per frequency: what was heard, and the rule that applies.
    if (p == "/api/freqtable")
    {
        auto tab = store.freqTable();
        auto ents = registry.entries();
        std::ostringstream o;
        o << '[';
        std::vector<bool> used(ents.size(), false);
        bool first = true;
        auto row = [&](double f, const RecordingStore::FreqStat* s, const FreqEntry* e)
        {
            if (!first) o << ',';
            first = false;
            int n = s ? s->voice + s->doubtful + s->other : 0;
            double avg = n ? s->scoreSum / n : 0.0;
            std::string digClass;
            if (s && s->digN)
            {
                int best = 0;
                for (auto& [k, c] : s->digClasses)
                    if (c > best) { best = c; digClass = k; }
            }
            std::string hint;
            if (!e || e->rule == "auto")
            {
                const double hf = s && s->featN ? s->hfSum / s->featN : -1, fl = s && s->featN ? s->flatSum / s->featN : -1,
                             st = s && s->featN ? s->steadySum / s->featN : -1;
                const double avgSec = s && n ? s->durationMs / 1000.0 / n : 0;
                // Thresholds are first guesses, to be tuned on reviewed recordings.
                if (s && s->featN >= 3 && s->voice == 0 && st > 0.9 && avgSec >= 20) hint = "steady";
                else if (s && s->featN >= 3 && s->voice == 0 && hf > 0.30 && fl > 0.45) hint = "digital";
                else if (s && s->other >= 5 && s->voice == 0 && s->doubtful == 0 && avg < 0.2) hint = "interference";
                else if (s && s->voice + s->doubtful >= 3 && avg > 0.4) hint = "voice";
                else if (s && s->vadN >= 5 && s->voice == 0 && s->vadSum / s->vadN < 0.10) hint = "nospeech";
                else if (s && s->vadN >= 5 && s->voice >= 3 && s->vadSum / s->vadN < 0.30) hint = "sparse";
            }
            o << "{\"f\":" << fmt(f, 0) << ",\"n\":" << n
              << ",\"voice\":" << (s ? s->voice : 0) << ",\"doubtful\":" << (s ? s->doubtful : 0)
              << ",\"other\":" << (s ? s->other : 0) << ",\"dur\":" << (s ? s->durationMs : 0)
              << ",\"avg\":" << fmt(avg, 2) << ",\"hf\":" << fmt(s && s->featN ? s->hfSum / s->featN : -1, 2)
              << ",\"fl\":" << fmt(s && s->featN ? s->flatSum / s->featN : -1, 2) << ",\"vad\":" << fmt(s && s->vadN ? s->vadSum / s->vadN : -1, 2) << ",\"last\":" << (s ? s->lastMs : 0)
              << ",\"kept\":" << (s ? s->kept : 0) << ",\"dig\":" << jsonEscape(digClass) << ",\"digN\":" << (s ? s->digN : 0)
              << ",\"bw\":" << fmt(s && s->bwN ? s->bw6Sum / s->bwN / 1000.0 : -1, 1)
              << ",\"rule\":" << jsonEscape(e ? e->rule : "") << ",\"list\":" << jsonEscape(e ? e->list : "")
              << ",\"label\":" << jsonEscape(e ? e->label : "") << ",\"hint\":" << jsonEscape(hint) << '}';
        };
        for (auto& s : tab)
        {
            const FreqEntry* e = nullptr;
            double best = kFreqMatchHz + 1;
            for (size_t i = 0; i < ents.size(); ++i)
            {
                double d = std::fabs(ents[i].freqHz - s.freqHz);
                if (d <= kFreqMatchHz && d < best) { best = d; e = &ents[i]; }
            }
            if (e)
                for (size_t i = 0; i < ents.size(); ++i)
                    if (&ents[i] == e) used[i] = true;
            row(s.freqHz, &s, e);
        }
        for (size_t i = 0; i < ents.size(); ++i)   // listed, nothing recorded yet
            if (!used[i]) row(ents[i].freqHz, nullptr, &ents[i]);
        o << ']';
        return HttpResponse::json(o.str());
    }

    // POST /api/freq/rule?f=<MHz>&rule=voice|ignore|auto[&label=][&purge=1]
    if (p == "/api/freq/rule" && post)
    {
        double hz = std::atof(req.q("f", "0").c_str()) * 1e6;
        std::string rule = req.q("rule", ""), err;
        if (hz <= 0) return HttpResponse::json("{\"ok\":0,\"error\":\"f missing\"}", 400);
        if (!registry.setRule(hz, rule, req.q("label", ""), err))
            return HttpResponse::json("{\"ok\":0,\"error\":" + jsonEscape(err) + "}", 400);
        int changed = 0;
        if (rule == "voice") { changed = store.markVoiceByFreq(hz, kFreqMatchHz); dataset.purgeByFreq(hz, kFreqMatchHz); }
        else if (rule == "ignore" && req.q("purge", "0") == "1") changed = store.removeByFreq(hz, kFreqMatchHz, 0);
        return HttpResponse::json("{\"ok\":1,\"changed\":" + std::to_string(changed) + "}");
    }

    // POST /api/freq/delete?f=<MHz>[&kind=voice|other|review]: kept ones stay.
    if (p == "/api/freq/delete" && post)
    {
        double hz = std::atof(req.q("f", "0").c_str()) * 1e6;
        if (hz <= 0) return HttpResponse::json("{\"ok\":0,\"error\":\"f missing\"}", 400);
        int n = store.removeByFreq(hz, kFreqMatchHz, kindOf(req.q("kind", "")));
        return HttpResponse::json("{\"ok\":1,\"deleted\":" + std::to_string(n) + "}");
    }

    if (p == "/api/lists")
    {
        auto ls = registry.lists();
        std::ostringstream o;
        o << '[';
        for (size_t i = 0; i < ls.size(); ++i)
        {
            if (i) o << ',';
            o << "{\"name\":" << jsonEscape(ls[i].name) << ",\"n\":" << ls[i].count
              << ",\"active\":" << (ls[i].active ? 1 : 0) << '}';
        }
        o << ']';
        return HttpResponse::json(o.str());
    }

    // GET /api/list/<name>.csv   POST /api/list/<name> (body = CSV)   POST /api/list/<name>/delete
    if (p.rfind("/api/list/", 0) == 0)
    {
        std::string name = p.substr(10), err;
        if (post && name.size() > 7 && name.compare(name.size() - 7, 7, "/delete") == 0)
        {
            name.resize(name.size() - 7);
            if (!registry.removeList(name, err))
                return HttpResponse::json("{\"ok\":0,\"error\":" + jsonEscape(err) + "}", 400);
            return HttpResponse::json("{\"ok\":1}");
        }
        if (post)
        {
            if (!registry.importCsv(name, req.body, err, req.q("channels", "0") == "1"))
                return HttpResponse::json("{\"ok\":0,\"error\":" + jsonEscape(err) + "}", 400);
            return HttpResponse::json("{\"ok\":1}");
        }
        if (name.size() > 4 && name.compare(name.size() - 4, 4, ".csv") == 0) name.resize(name.size() - 4);
        std::string csv;
        if (!registry.exportCsv(name, csv)) return HttpResponse::text(404, "not found");
        HttpResponse r;
        r.contentType = "text/csv; charset=utf-8";
        r.body = csv;
        r.downloadName = name + ".csv";
        return r;
    }

    if (p == "/api/telegram/test" && post)
    {
        std::string e = telegram.sendTest(req.q("name", ""));
        return HttpResponse::json(std::string("{\"ok\":") + (e.empty() ? "1" : "0") + ",\"error\":" + jsonEscape(e) + "}");
    }
    if (p == "/api/icecast")
    {
        auto t = icecast.stats();
        return HttpResponse::json("{\"enabled\":" + std::to_string(t.enabled ? 1 : 0) + ",\"streams\":" + std::to_string(t.streams) +
                                  ",\"connected\":" + std::to_string(t.connected) + ",\"bytes\":" + std::to_string(t.bytes) +
                                  ",\"reconnects\":" + std::to_string(t.reconnects) + ",\"error\":" + jsonEscape(t.lastError) + "}");
    }
    if (p == "/api/telegram")
    {
        Config c;
        {
            std::lock_guard<std::mutex> lk(cfgMtx);
            c = cfg;
        }
        auto t = telegram.stats();
        auto per = telegram.targetStats();
        auto statOf = [&](const std::string& n, std::ostringstream& o)
        {
            for (auto& [nm, x] : per)
                if (nm == n)
                {
                    o << ",\"active\":" << (x.enabled ? 1 : 0) << ",\"sent\":" << x.sent << ",\"failed\":" << x.failed << ",\"skipped\":" << x.skipped
                      << ",\"filtered\":" << x.filtered << ",\"error\":" << jsonEscape(x.lastError);
                    return;
                }
            o << ",\"active\":0,\"sent\":0,\"failed\":0,\"skipped\":0,\"filtered\":0,\"error\":\"\"";
        };
        std::ostringstream o;
        o << "{\"enabled\":" << (t.enabled ? 1 : 0) << ",\"sent\":" << t.sent << ",\"failed\":" << t.failed << ",\"skipped\":" << t.skipped
          << ",\"filtered\":" << t.filtered << ",\"error\":" << jsonEscape(t.lastError) << ",\"main\":" << (c.telegramChat.empty() ? 0 : 1)
          << ",\"targets\":[";
        bool f1 = true;
        for (auto& sp : c.telegramTargets)
        {
            TelegramNotifier::Settings s;
            std::string e;
            const bool ok = TelegramNotifier::Settings::fromSpec(c, sp.name, sp.over, s, e);
            if (!f1) o << ',';
            f1 = false;
            o << "{\"name\":" << jsonEscape(sp.name) << ",\"over\":" << jsonEscape(Config::overToText(sp.over)) << ",\"valid\":" << (ok ? 1 : 0)
              << ",\"problem\":" << jsonEscape(ok ? "" : e);
            statOf(sp.name, o);
            o << '}';
        }
        o << "]}";
        return HttpResponse::json(o.str());
    }
    if (p == "/api/telegram/save" && post)
    {
        auto f = req.form();
        std::string name = f["name"], err;
        if (!Config::validReceiverName(name) || name == "main")
            return HttpResponse::json("{\"ok\":0,\"error\":\"name: letters, digits, _ and - (up to 20), not 'main'\"}", 400);
        auto over = Config::overFromText(f["over"]);
        {
            std::lock_guard<std::mutex> lk(cfgMtx);
            TelegramNotifier::Settings tmp;
            if (!TelegramNotifier::Settings::fromSpec(cfg, name, over, tmp, err))
                return HttpResponse::json("{\"ok\":0,\"error\":" + jsonEscape(err) + "}", 400);
            bool found = false;
            for (auto& r : cfg.telegramTargets)
                if (r.name == name) { r.over = over; found = true; }
            if (!found) cfg.telegramTargets.push_back({name, over});
            if (!cfg.save(cfgPath)) logWrite("[api] cannot save %s", cfgPath.c_str());
            telegram.configure(cfg);
        }
        return HttpResponse::json("{\"ok\":1}");
    }
    if (p == "/api/telegram/delete" && post)
    {
        std::string name = req.q("name", "");
        std::lock_guard<std::mutex> lk(cfgMtx);
        auto it = std::remove_if(cfg.telegramTargets.begin(), cfg.telegramTargets.end(), [&](const Config::TelegramSpec& r) { return r.name == name; });
        if (it == cfg.telegramTargets.end()) return HttpResponse::json("{\"ok\":0,\"error\":\"no such target\"}", 404);
        cfg.telegramTargets.erase(it, cfg.telegramTargets.end());
        if (!cfg.save(cfgPath)) logWrite("[api] cannot save %s", cfgPath.c_str());
        telegram.configure(cfg);
        return HttpResponse::json("{\"ok\":1}");
    }

    // ---- anti-jam ----
    if (p == "/api/antijam")
    {
        const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        std::ostringstream o;
        o << "{\"quarantine\":" << (quarantine.enabled() ? 1 : 0) << ",\"receivers\":[";
        {
            std::lock_guard<std::mutex> lk(rxMtx);
            bool f1 = true;
            for (auto& r : rxs)
            {
                Scanner::Status s = r->sc->status();
                float mx = 0;
                for (float v : s.windowJam) mx = std::max(mx, v);
                if (!f1) o << ',';
                f1 = false;
                o << "{\"name\":" << jsonEscape(r->name) << ",\"jam\":" << fmt(s.jamDb, 1) << ",\"max\":" << fmt(mx, 1) << ",\"overloads\":" << s.overloads << ",\"clip\":" << fmt(s.clipRatio * 100.0, 3) << ",\"gainLevel\":" << s.gainLevel << ",\"gainText\":" << jsonEscape(s.gainText) << ",\"windows\":[";
                for (size_t i = 0; i < s.windows.size() && i < s.windowJam.size(); ++i)
                    o << (i ? "," : "") << "{\"lo\":" << fmt(s.windows[i].lo / 1e6, 4) << ",\"hi\":" << fmt(s.windows[i].hi / 1e6, 4) << ",\"jam\":" << fmt(s.windowJam[i], 1) << '}';
                o << "]}";
            }
        }
        o << "],\"entries\":[";
        bool f2 = true;
        for (auto& e : quarantine.list())
        {
            if (!f2) o << ',';
            f2 = false;
            o << "{\"mhz\":" << fmt(e.freqHz / 1e6, 4) << ",\"strikes\":" << e.strikes << ",\"level\":" << e.level
              << ",\"radius\":" << fmt(e.radiusHz / 1e3, 0) << ",\"left\":" << (e.untilMs > now ? (e.untilMs - now) / 1000 : 0) << ",\"hits\":" << e.skipped
              << ",\"state\":\"" << e.state << "\",\"changed_at\":\"" << HubReporter::isoTime(e.changedMs) << "\"}";
        }
        o << "]}";
        return HttpResponse::json(o.str());
    }
    // ---- Dataset capture prototype (dataset_bench): cost of the raw-IQ side listener, read-only ----
    if (p == "/api/dataset")
    {
        std::ostringstream o;
        {
            const DatasetStore::Stats ds = dataset.stats();
            o << "{\"quarantine\":{\"dir\":" << jsonEscape(ds.dir) << ",\"samples\":" << ds.files << ",\"bytes\":" << ds.bytes
              << ",\"written\":" << ds.written << ",\"skipped_limit\":" << ds.skippedLimit << ",\"dropped\":" << ds.dropped << ",\"purged\":" << ds.purged
              << ",\"expired\":" << ds.expired << ",\"failed\":" << ds.failed << "},\"receivers\":[";
        }
        bool first = true;
        std::lock_guard<std::mutex> lk(rxMtx);
        for (auto& r : rxs)
        {
            Scanner::Status s = r->sc->status();
            if (!first) o << ',';
            first = false;
            o << "{\"name\":" << jsonEscape(r->name) << ",\"bench\":" << (s.tapOn ? "true" : "false")
              << ",\"blocks\":" << s.tapBlocks << ",\"dropped\":" << s.tapDropped << ",\"queue_max\":" << s.tapQueueMax
              << ",\"busy_pct_of_core\":" << fmt(s.tapBusyPct, 1) << ",\"slowest_block_ms\":" << fmt(s.tapMaxBlockMs, 1)
              << ",\"out_rate_hz\":" << fmt(s.tapOutHz, 0) << '}';
        }
        o << "]}";
        return HttpResponse::json(o.str());
    }
    // ---- State of the radio environment for other programs (RF Analytics Hub): read-only ----
    if (p == "/api/interference")
    {
        const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        std::string site;
        {
            std::lock_guard<std::mutex> l2(cfgMtx);
            site = cfg.site;
        }
        std::ostringstream o;
        o << "{\"schema\":\"airbandscan.interference/1\",\"timestamp\":" << jsonEscape(HubReporter::isoTime(now)) << ",\"site\":" << jsonEscape(site)
          << ",\"valid_for_sec\":10,\"coincidence_enabled\":" << (quarantine.widebandEnabled() ? "true" : "false") << ",\"sensors\":[";
        bool f1 = true;
        for (auto& s : hubSensors())
        {
            if (!f1) o << ',';
            f1 = false;
            o << "{\"sensor_id\":" << jsonEscape(s.sensorId) << ",\"receiver\":" << jsonEscape(s.receiver) << ",\"source_app\":\"AirBandScan\",\"sensor_type\":\"sdr\""
              << ",\"hardware_profile\":" << jsonEscape(s.hardwareProfile) << ",\"independence_group\":" << jsonEscape(s.independenceGroup)
              << ",\"band\":" << jsonEscape(s.band.empty() ? "unknown" : s.band) << ",\"range_mhz\":[" << fmt(s.loMhz, 4) << ',' << fmt(s.hiMhz, 4) << ']'
              << ",\"calibration_profile\":" << jsonEscape(s.calibration)
              << ",\"metadata\":{\"device\":" << jsonEscape(s.device) << ",\"antenna\":" << jsonEscape(s.antenna) << ",\"filter\":" << jsonEscape(s.filter)
              << ",\"gain_db\":" << (s.gainDb < 0 ? "null" : fmt(s.gainDb, 1)) << ",\"ppm\":" << fmt(s.ppm, 1) << ",\"converter_mhz\":" << fmt(s.converterMhz, 3)
              << ",\"sample_rate_hz\":" << fmt(s.fs, 0) << '}'
              << ",\"state\":" << jsonEscape(s.state) << ",\"data_validity\":" << jsonEscape(s.validity)
              << ",\"measurement_quality\":{\"score\":" << fmt(s.score, 2) << ",\"gain_level\":" << s.gainLevel << ",\"gain_note\":" << jsonEscape(s.gainNote)
              << ",\"overload_detected\":" << (s.overloadRecent ? "true" : "false") << ",\"adc_clipping_pct\":" << (s.clipPct < 0 ? "null" : fmt(s.clipPct, 3))
              << ",\"notes\":" << jsonEscape(s.notes) << '}'
              << ",\"metrics\":{\"noise_floor_delta_db\":" << fmt(s.jam, 1) << ",\"noise_floor_delta_max_db\":" << fmt(s.jamMax, 1)
              << ",\"wideband_coincidence\":" << (s.coincidence ? "true" : "false") << ",\"overloads_total\":" << s.overloadsTotal << ",\"overloads_last_min\":" << s.overloadsMin
              << ",\"silenced_frequencies\":" << s.silenced << '}'
              << ",\"interference\":{\"suspected\":" << (s.state == "suspected" ? "true" : "false") << ",\"reasons\":[";
            for (size_t i = 0; i < s.reasons.size(); ++i) o << (i ? "," : "") << '"' << s.reasons[i] << '"';
            o << "],\"silenced\":" << s.silencedJson;
            if (!s.zonesJson.empty() && s.zonesJson != "[]") o << ",\"zones\":" << s.zonesJson;
            o << "}}";
        }
        o << "]}";
        return HttpResponse::json(o.str());
    }
    if (p == "/api/hub")
    {
        auto t = hub.stats();
        std::ostringstream o;
        o << "{\"enabled\":" << (t.enabled ? 1 : 0) << ",\"url\":" << jsonEscape(t.url) << ",\"lastOk\":" << t.lastOkMs << ",\"lastTry\":" << t.lastTryMs
          << ",\"sent\":" << t.sent << ",\"failed\":" << t.failed << ",\"error\":" << jsonEscape(t.lastError) << ",\"version\":" << jsonEscape(t.hubVersion)
          << ",\"auth\":" << (t.authEnabled ? 1 : 0) << ",\"sensors\":[";
        for (size_t i = 0; i < t.sensors.size(); ++i) o << (i ? "," : "") << "{\"id\":" << jsonEscape(t.sensors[i].first) << ",\"status\":" << jsonEscape(t.sensors[i].second) << '}';
        o << "]}";
        return HttpResponse::json(o.str());
    }
    if (p == "/api/hub/test" && post)
    {
        std::string info;
        const std::string e = hub.test(info);
        return HttpResponse::json(std::string("{\"ok\":") + (e.empty() ? "1" : "0") + ",\"info\":" + jsonEscape(info) + ",\"error\":" + jsonEscape(e) + "}");
    }
    if (p == "/api/antijam/release" && post)
    {
        const bool ok = quarantine.release(std::atof(req.q("mhz", "0").c_str()) * 1e6);
        return HttpResponse::json(std::string("{\"ok\":") + (ok ? "1" : "0") + "}");
    }
    if (p == "/api/antijam/clear" && post)
    {
        quarantine.clear();
        return HttpResponse::json("{\"ok\":1}");
    }

    // ---- ADS-B ----
    if (p == "/api/adsb")
    {
        AdsbSnapshot s = adsb.snapshot();
        std::ostringstream o;
        o << "{\"enabled\":" << (adsb.enabled() ? 1 : 0) << ",\"ok\":" << (s.ok ? 1 : 0) << ",\"error\":" << jsonEscape(s.error)
          << ",\"station\":" << (adsb.hasStation() ? 1 : 0) << ",\"lat\":" << fmt(adsb.stationLat(), 5) << ",\"lon\":" << fmt(adsb.stationLon(), 5)
          << ",\"updated\":" << s.updatedMs << ",\"msgs\":" << s.messagesTotal << ",\"mps\":" << fmt(s.messagesPerSec, 1)
          << ",\"withPos\":" << s.withPos << ",\"maxToday\":" << fmt(s.maxRangeTodayKm, 1) << ",\"ranges\":[";
        for (int i = 0; i < 36; ++i) o << (i ? "," : "") << fmt(s.maxRangeKm[i], 1);
        o << "],\"history\":[";
        for (size_t i = 0; i < s.history.size(); ++i) o << (i ? "," : "") << '[' << s.history[i].first << ',' << s.history[i].second << ']';
        o << "],\"aircraft\":[";
        bool f1 = true;
        for (auto& a : s.aircraft)
        {
            if (!f1) o << ',';
            f1 = false;
            o << "{\"hex\":" << jsonEscape(a.hex) << ",\"fl\":" << jsonEscape(a.flight) << ",\"sq\":" << jsonEscape(a.squawk)
              << ",\"alt\":" << (a.altFt == -100000 ? "null" : std::to_string(a.altFt)) << ",\"gnd\":" << (a.ground ? 1 : 0)
              << ",\"gs\":" << fmt(a.gs, 0) << ",\"trk\":" << fmt(a.track, 0) << ",\"rssi\":" << fmt(a.rssi, 1)
              << ",\"seen\":" << fmt(a.seen, 1) << ",\"dist\":" << fmt(a.distKm, 1) << ",\"brg\":" << fmt(a.bearing, 0)
              << ",\"pos\":" << (a.hasPos ? 1 : 0);
            if (a.hasPos) o << ",\"lat\":" << fmt(a.lat, 5) << ",\"lon\":" << fmt(a.lon, 5);
            o << '}';
        }
        o << "]}";
        return HttpResponse::json(o.str());
    }

    // ---- exports ----
    if (p == "/api/export")
    {
        Config c;
        {
            std::lock_guard<std::mutex> lk(cfgMtx);
            c = cfg;
        }
        auto st = exporter.status();
        std::ostringstream o;
        o << "{\"dir\":" << jsonEscape(c.exportsDir) << ",\"token\":" << (telegram.hasToken() ? 1 : 0) << ",\"profiles\":[";
        bool f1 = true;
        for (auto& s : c.exports)
        {
            ExportProfile pr;
            std::string e;
            const bool ok = ExportProfile::parse(s.name, s.over, pr, e);
            ExportManager::Status x;
            for (auto& y : st) if (y.name == s.name) x = y;
            if (!f1) o << ',';
            f1 = false;
            o << "{\"name\":" << jsonEscape(s.name) << ",\"over\":" << jsonEscape(Config::overToText(s.over))
              << ",\"valid\":" << (ok ? 1 : 0) << ",\"problem\":" << jsonEscape(ok ? "" : e)
              << ",\"running\":" << (x.running ? 1 : 0) << ",\"last\":" << x.lastRunMs << ",\"attempt\":" << x.lastAttemptMs
              << ",\"calls\":" << x.lastCalls << ",\"parts\":" << x.lastParts << ",\"bytes\":" << x.lastBytes
              << ",\"runs\":" << x.runs << ",\"failures\":" << x.failures << ",\"error\":" << jsonEscape(x.lastError)
              << ",\"file\":" << jsonEscape(x.lastFile) << '}';
        }
        o << "]}";
        return HttpResponse::json(o.str());
    }
    if (p == "/api/export/save" && post)
    {
        auto f = req.form();
        std::string name = f["name"], err;
        if (!Config::validReceiverName(name))
            return HttpResponse::json("{\"ok\":0,\"error\":\"name: letters, digits, _ and - (up to 20)\"}", 400);
        auto over = Config::overFromText(f["over"]);
        ExportProfile pr;
        if (!ExportProfile::parse(name, over, pr, err))
            return HttpResponse::json("{\"ok\":0,\"error\":" + jsonEscape(err) + "}", 400);
        {
            std::lock_guard<std::mutex> lk(cfgMtx);
            bool found = false;
            for (auto& r : cfg.exports)
                if (r.name == name) { r.over = over; found = true; }
            if (!found) cfg.exports.push_back({name, over});
            if (!cfg.save(cfgPath)) logWrite("[api] cannot save %s", cfgPath.c_str());
            exporter.configure(cfg);
        }
        return HttpResponse::json("{\"ok\":1}");
    }
    if (p == "/api/export/delete" && post)
    {
        std::string name = req.q("name", "");
        std::lock_guard<std::mutex> lk(cfgMtx);
        auto it = std::remove_if(cfg.exports.begin(), cfg.exports.end(), [&](const Config::ExportSpec& r) { return r.name == name; });
        if (it == cfg.exports.end()) return HttpResponse::json("{\"ok\":0,\"error\":\"no such profile\"}", 404);
        cfg.exports.erase(it, cfg.exports.end());
        if (!cfg.save(cfgPath)) logWrite("[api] cannot save %s", cfgPath.c_str());
        exporter.configure(cfg);
        return HttpResponse::json("{\"ok\":1}");
    }
    if (p == "/api/export/run" && post)
    {
        std::string err;
        if (!exporter.runNow(req.q("name", ""), err)) return HttpResponse::json("{\"ok\":0,\"error\":" + jsonEscape(err) + "}", 404);
        return HttpResponse::json("{\"ok\":1}");
    }

    // ---- receivers ----
    if (p == "/api/receivers")
    {
        Config c;
        {
            std::lock_guard<std::mutex> lk(cfgMtx);
            c = cfg;
        }
        std::ostringstream o;
        o << '[';
        bool f1 = true;
        for (auto& n : c.receiverNames())
        {
            Config ec;
            std::string e;
            c.forReceiver(n, ec, e);
            std::string text;
            for (auto& r : c.receivers)
                if (r.name == n) text = Config::overToText(r.over);
            if (!f1) o << ',';
            f1 = false;
            o << "{\"name\":" << jsonEscape(n) << ",\"over\":" << jsonEscape(text)
              << ",\"device\":" << jsonEscape(ec.device + (ec.deviceSerial.empty() ? "" : " #" + ec.deviceSerial))
              << ",\"mode\":" << jsonEscape(ec.scanMode) << ",\"implicit\":" << (c.receivers.empty() ? 1 : 0) << '}';
        }
        o << ']';
        return HttpResponse::json(o.str());
    }
    // POST /api/receivers/save  form: name, over (key = value lines)
    if (p == "/api/receivers/save" && post)
    {
        auto f = req.form();
        std::string name = f["name"], err;
        if (!Config::validReceiverName(name))
            return HttpResponse::json("{\"ok\":0,\"error\":\"name: letters, digits, _ and - (up to 20)\"}", 400);
        auto over = Config::overFromText(f["over"]);
        for (auto& [k, v] : over)
            if (Config::isGlobalKey(k))
                return HttpResponse::json("{\"ok\":0,\"error\":" + jsonEscape(k + " is a global setting, set it in Settings") + "}", 400);
        {
            std::lock_guard<std::mutex> lk(cfgMtx);
            Config c = cfg;
            if (c.receivers.empty() && name != "main")   // the implicit receiver becomes explicit
                c.receivers.push_back({"main", {}});
            bool found = false;
            for (auto& r : c.receivers)
                if (r.name == name) { r.over = over; found = true; }
            if (!found) c.receivers.push_back({name, over});
            Config tmp;
            if (!c.forReceiver(name, tmp, err))
                return HttpResponse::json("{\"ok\":0,\"error\":" + jsonEscape(err) + "}", 400);
            cfg = c;
            if (!cfg.save(cfgPath)) logWrite("[api] cannot save %s", cfgPath.c_str());
        }
        bool ok = startActive(err);
        return HttpResponse::json(std::string("{\"ok\":1,\"started\":") + (ok ? "1" : "0") + ",\"error\":" + jsonEscape(ok ? "" : err) + "}");
    }
    if (p == "/api/receivers/delete" && post)
    {
        std::string name = req.q("name", ""), err;
        {
            std::lock_guard<std::mutex> lk(cfgMtx);
            Config c = cfg;
            auto it = std::remove_if(c.receivers.begin(), c.receivers.end(), [&](const Config::ReceiverSpec& r) { return r.name == name; });
            if (it == c.receivers.end()) return HttpResponse::json("{\"ok\":0,\"error\":\"no such receiver\"}", 404);
            c.receivers.erase(it, c.receivers.end());
            cfg = c;
            if (!cfg.save(cfgPath)) logWrite("[api] cannot save %s", cfgPath.c_str());
        }
        bool ok = startActive(err);
        return HttpResponse::json(std::string("{\"ok\":1,\"started\":") + (ok ? "1" : "0") + ",\"error\":" + jsonEscape(ok ? "" : err) + "}");
    }

    if (p == "/api/config")
    {
        if (post)
        {
            std::string err;
            Config c;
            {
                std::lock_guard<std::mutex> lk(cfgMtx);
                c = cfg;
            }
            auto form = req.form();
            for (const char* secret : {"telegram_token", "icecast_password", "telegram_proxy", "hub_token"})   // the page never sees secrets
                if (form[secret] == "********") form.erase(secret);
            if (!c.fromMap(form, err)) return HttpResponse::json("{\"ok\":0,\"error\":" + jsonEscape(err) + "}", 400);
            {
                std::lock_guard<std::mutex> lk(cfgMtx);
                cfg = c;
                if (!cfg.save(cfgPath)) logWrite("[api] cannot save %s", cfgPath.c_str());
            }
            if (store.root() != c.recordingsDir)
            {
                store.setRoot(c.recordingsDir);
                store.load();
            }
            logWrite("[api] configuration updated, restarting the %s", c.runMode == "satellite" ? "satellite receiver" : "scanner");
            bool ok = startActive(err);
            return HttpResponse::json(std::string("{\"ok\":1,\"started\":") + (ok ? "1" : "0") +
                                      ",\"error\":" + jsonEscape(ok ? "" : err) + "}");
        }
        std::map<std::string, std::string> m;
        {
            std::lock_guard<std::mutex> lk(cfgMtx);
            m = cfg.toMap();
        }
        std::ostringstream o;
        o << "{\"config\":{";
        bool first = true;
        for (auto& [k, v] : m)
        {
            if (!first) o << ',';
            first = false;
            o << jsonEscape(k) << ':' << jsonEscape((k == "telegram_token" || k == "icecast_password" || k == "hub_token" || (k == "telegram_proxy" && v.find('@') != std::string::npos)) && !v.empty() ? "********" : v);
        }
        o << "},\"devices\":" << deviceTypes() << ",\"mp3\":" << jsonEscape(mp3Backend()) << '}';
        return HttpResponse::json(o.str());
    }

    if (p == "/api/devices")
    {
        std::string addr = req.q("address", "");
        if (addr.empty())
        {
            std::lock_guard<std::mutex> lk(cfgMtx);
            addr = cfg.rtlTcpAddress;
        }
        auto list = Scanner::listDevices(req.q("type", "rtlsdr"), addr);
        std::ostringstream o;
        o << '[';
        for (size_t i = 0; i < list.size(); ++i)
        {
            if (i) o << ',';
            o << "{\"index\":" << list[i].index << ",\"name\":" << jsonEscape(list[i].name)
              << ",\"serial\":" << jsonEscape(list[i].serial) << '}';
        }
        o << ']';
        return HttpResponse::json(o.str());
    }

    if (p == "/api/start" && post)
    {
        std::string err;
        std::string rxn = req.q("rx", "");
        bool ok = rxn.empty() ? startActive(err) : startReceiver(rxn, err);
        return HttpResponse::json(std::string("{\"ok\":") + (ok ? "1" : "0") + ",\"error\":" + jsonEscape(err) + "}");
    }
    if (p == "/api/stop" && post)
    {
        if (!req.q("rx", "").empty()) stopReceiver(req.q("rx", ""));
        else stopScanner();
        return HttpResponse::json("{\"ok\":1}");
    }

    // /api/rec/<id>/delete  /api/rec/<id>/voice?v=0|1  /api/rec/<id>/keep?v=0|1
    if (p.rfind("/api/rec/", 0) == 0 && post)
    {
        std::string rest = p.substr(9);
        size_t sl = rest.find('/');
        if (sl == std::string::npos) return HttpResponse::text(404, "not found");
        std::string id = rest.substr(0, sl), act = rest.substr(sl + 1);
        bool ok = false;
        if (act == "delete") { ok = store.remove(id); dataset.purge(id); }
        else if (act == "type")
        {
            // Human annotation for the dataset flow. t empty = clear. Never changes voice/keep/rules.
            std::string err;
            const std::string t = req.q("t", ""), st = req.q("st", "confirmed");
            ok = store.setSignal(id, t, req.q("src", ""), req.q("note", ""), st, err);
            if (!ok) return HttpResponse::json("{\"ok\":0,\"error\":" + jsonEscape(err) + "}", err == "not found" ? 404 : 400);
            const bool clip = dataset.annotate(id, t, req.q("src", ""), req.q("note", "").substr(0, 300), st);
            return HttpResponse::json(std::string("{\"ok\":1,\"clip\":") + (clip ? "1" : "0") + "}");
        }
        else if (act == "keep") ok = store.setKeep(id, req.q("v", "1") == "1");
        else if (act == "voice")
        {
            ok = store.setVoice(id, req.q("v", "1") == "1");
            if (ok && req.q("v", "1") == "1") dataset.purge(id);   // speech: its IQ clip must not stay on the disk
        }
        else return HttpResponse::text(404, "not found");
        return HttpResponse::json(std::string("{\"ok\":") + (ok ? "1" : "0") + "}", ok ? 200 : 404);
    }

    // Bulk delete: /api/recordings/delete?kind=other[&before=ms]
    // Bulk annotation (dataset flow): every non-voice recording of the list that matches the filters. dry=1 only counts.
    if (p == "/api/recordings/type" && post)
    {
        RecordingStore::Query q;
        q.kind = kindOf(req.q("kind", "other"));
        q.limit = 1000000;
        q.freqHz = std::atof(req.q("freq", "0").c_str()) * 1e6;
        const double fmin = std::atof(req.q("fmin", "0").c_str()) * 1e6, fmax = std::atof(req.q("fmax", "0").c_str()) * 1e6;
        const std::string t = req.q("t", ""), st = req.q("st", "confirmed"), src = req.q("src", ""), note = req.q("note", "").substr(0, 300);
        const bool dry = req.q("dry", "0") == "1", overwrite = req.q("overwrite", "0") == "1";
        if (!dry && t.empty()) return HttpResponse::json("{\"ok\":0,\"error\":\"choose a signal type\"}", 400);
        if (!t.empty() && !sigtypes::validType(t)) return HttpResponse::json("{\"ok\":0,\"error\":\"unknown signal type\"}", 400);
        if (!src.empty() && !sigtypes::validSource(src)) return HttpResponse::json("{\"ok\":0,\"error\":\"unknown source\"}", 400);
        int total = 0;
        auto items = store.list(q, total);
        int matched = 0, labelled = 0, skippedVoice = 0, skippedLabelled = 0, clips = 0;
        for (auto& r : items)
        {
            if (fmin > 0 && r.freqHz < fmin) continue;
            if (fmax > 0 && r.freqHz > fmax) continue;
            if (r.voice || r.ruleVoice) { ++skippedVoice; continue; }
            if (!r.sigType.empty() && !overwrite) { ++skippedLabelled; continue; }
            ++matched;
            if (dry || matched > 5000) continue;
            std::string err;
            if (!store.setSignal(r.id, t, src, note, st, err)) continue;
            ++labelled;
            if (dataset.annotate(r.id, t, src, note, st)) ++clips;
        }
        return HttpResponse::json("{\"ok\":1,\"matched\":" + std::to_string(matched) + ",\"labelled\":" + std::to_string(labelled) + ",\"clips\":" + std::to_string(clips) +
                                  ",\"skipped_voice\":" + std::to_string(skippedVoice) + ",\"skipped_labelled\":" + std::to_string(skippedLabelled) + "}");
    }

    if (p == "/api/recordings/delete" && post)
    {
        RecordingStore::Query q;
        q.kind = kindOf(req.q("kind", "other"));
        q.limit = 1000000;
        int total = 0;
        auto items = store.list(q, total);
        int64_t before = std::atoll(req.q("before", "0").c_str());
        int n = 0;
        for (auto& r : items)
            if (!r.keep && (before == 0 || r.startMs < before)) { n += store.remove(r.id) ? 1 : 0; dataset.purge(r.id); }
        return HttpResponse::json("{\"ok\":1,\"deleted\":" + std::to_string(n) + "}");
    }

    return HttpResponse::text(404, "not found");
}
