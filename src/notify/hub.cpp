#include "notify/hub.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "engine/config.h"
#include "util/log.h"

namespace fs = std::filesystem;

#ifdef _WIN32
#define POPEN _popen
#define PCLOSE _pclose
#else
#define POPEN popen
#define PCLOSE pclose
#endif

static int64_t nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

static std::string jstr(const std::string& s)
{
    std::string o = "\"";
    for (unsigned char ch : s)
    {
        switch (ch)
        {
        case '"': o += "\\\""; break;
        case '\\': o += "\\\\"; break;
        case '\n': o += "\\n"; break;
        case '\r': o += "\\r"; break;
        case '\t': o += "\\t"; break;
        default:
            if (ch < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", ch); o += b; }
            else o += (char)ch;
        }
    }
    return o + "\"";
}

static std::string num(double v, int prec)
{
    if (!std::isfinite(v)) return "null";
    char b[48];
    std::snprintf(b, sizeof b, "%.*f", prec, v);
    return b;
}

static std::string curlQuote(const std::string& s)
{
    std::string o = "\"";
    for (char ch : s)
    {
        switch (ch)
        {
        case '\\': o += "\\\\"; break;
        case '"': o += "\\\""; break;
        case '\n': o += "\\n"; break;
        case '\r': o += "\\r"; break;
        case '\t': o += "\\t"; break;
        default: o += ch;
        }
    }
    return o + "\"";
}

static std::string safeId(const std::string& s)
{
    std::string o;
    for (char ch : s) o += ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '.') ? ch : '_';
    return o;
}

std::string HubReporter::isoTime(int64_t ms)
{
    std::time_t t = (std::time_t)(ms / 1000);
    std::tm g{};
#ifdef _WIN32
    gmtime_s(&g, &t);
#else
    gmtime_r(&t, &g);
#endif
    char b[48];
    std::snprintf(b, sizeof b, "%04d-%02d-%02dT%02d:%02d:%02dZ", g.tm_year + 1900, g.tm_mon + 1, g.tm_mday, g.tm_hour, g.tm_min, g.tm_sec);
    return b;
}

static std::string bandOf(const HubSensor& s) { return s.band == "HF" || s.band == "VHF" || s.band == "UHF" || s.band == "L-Band" ? s.band : ""; }

std::string HubReporter::registerJson(const HubSensor& s)
{
    std::ostringstream o;
    o << "{\"sensor_id\":" << jstr(s.sensorId) << ",\"sensor_type\":\"sdr\",\"hardware_profile\":" << jstr(s.hardwareProfile);
    o << ",\"bands\":[";
    if (!bandOf(s).empty()) o << jstr(bandOf(s));
    o << "],\"location\":" << (s.site.empty() ? "null" : jstr(s.site)) << ",\"calibration_profile\":" << jstr(s.calibration)
      << ",\"physical_device_id\":" << (s.physicalDeviceId.empty() ? "null" : jstr(s.physicalDeviceId))
      << ",\"receiver_chain_id\":" << jstr(s.sensorId)
      << ",\"antenna_id\":" << (s.antenna.empty() ? "null" : jstr(safeId(s.antenna)))
      << ",\"location_id\":" << (s.site.empty() ? "null" : jstr(safeId(s.site)))
      << ",\"independence_group\":" << jstr(s.independenceGroup) << ",\"sensor_role\":\"primary\""
      << ",\"metadata\":{\"source_app\":\"AirBandScan\",\"receiver\":" << jstr(s.receiver) << ",\"device\":" << jstr(s.device)
      << ",\"antenna\":" << jstr(s.antenna) << ",\"filter\":" << jstr(s.filter) << ",\"gain_db\":" << (s.gainDb < 0 ? "null" : num(s.gainDb, 1))
      << ",\"ppm\":" << num(s.ppm, 1) << ",\"converter_mhz\":" << num(s.converterMhz, 3) << ",\"sample_rate_hz\":" << num(s.fs, 0)
      << ",\"range_mhz\":[" << num(s.loMhz, 4) << ',' << num(s.hiMhz, 4) << "]}}";
    return o.str();
}

std::string HubReporter::telemetryJson(const HubSensor& s, const std::string& iso, double validForS)
{
    const double lo = s.loMhz, hi = s.hiMhz;
    std::ostringstream o;
    o << "{\"timestamp\":" << jstr(iso) << ",\"sensor_id\":" << jstr(s.sensorId) << ",\"sensor_type\":\"sdr\"";
    if (!bandOf(s).empty()) o << ",\"band\":" << jstr(bandOf(s));
    o << ",\"frequency_mhz\":" << num((lo + hi) / 2, 4) << ",\"bandwidth_khz\":" << num(std::max(0.001, (hi - lo) * 1000.0), 1)
      << ",\"freq_low_mhz\":" << num(lo, 4) << ",\"freq_high_mhz\":" << num(hi, 4)
      << ",\"measurement_quality\":{\"score\":" << num(s.score, 2) << ",\"gain_db\":" << (s.gainDb < 0 ? "null" : num(s.gainDb, 1))
      << ",\"overload_detected\":" << (s.overloadRecent ? "true" : "false") << ",\"adc_clipping_pct\":" << (s.clipPct < 0 ? "null" : num(std::min(100.0, s.clipPct), 3))
      << ",\"notes\":" << (s.notes.empty() ? "null" : jstr(s.notes)) << '}'
      << ",\"calibration_profile\":" << jstr(s.calibration) << ",\"data_validity\":" << jstr(s.validity) << ",\"valid_for_sec\":" << num(validForS, 0)
      << ",\"metrics\":{\"source_app\":\"AirBandScan\",\"state\":" << jstr(s.state) << ",\"noise_floor_delta_db\":" << num(s.jam, 1)
      << ",\"noise_floor_delta_max_db\":" << num(s.jamMax, 1) << ",\"wideband_coincidence\":" << (s.coincidence ? "true" : "false")
      << ",\"overloads_total\":" << s.overloadsTotal << ",\"overloads_last_min\":" << s.overloadsMin << ",\"gain_level\":" << s.gainLevel
      << ",\"silenced_frequencies\":" << s.silenced << ",\"reasons\":[";
    for (size_t i = 0; i < s.reasons.size(); ++i) o << (i ? "," : "") << jstr(s.reasons[i]);
    o << "]";
    if (!s.zonesJson.empty() && s.zonesJson != "[]") o << ",\"zones\":" << s.zonesJson;
    o << "}}";
    return o.str();
}

HubReporter::~HubReporter()
{
    stop_ = true;
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void HubReporter::setProvider(Provider p)
{
    std::lock_guard<std::mutex> lk(mtx_);
    provider_ = std::move(p);
}

void HubReporter::configure(const Config& c)
{
    {
        std::lock_guard<std::mutex> lk(mtx_);
        const bool changed = url_ != c.hubUrl || token_ != c.hubToken;
        enabled_ = c.hubEnabled && !c.hubUrl.empty();
        url_ = c.hubUrl;
        while (!url_.empty() && url_.back() == '/') url_.pop_back();
        token_ = c.hubToken;
        intervalS_ = std::max(5, std::min(300, c.hubIntervalS));
        st_.enabled = enabled_;
        st_.url = url_;
        if (changed || !enabled_) { track_.clear(); fails_ = 0; backoffUntil_ = 0; }
        if (enabled_ && !thread_.joinable()) thread_ = std::thread([this] { worker(); });
    }
    cv_.notify_all();
}

HubReporter::Stats HubReporter::stats() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    Stats s = st_;
    s.enabled = enabled_;
    s.url = url_;
    s.sensors.clear();
    for (auto& [id, t] : track_) s.sensors.push_back({id, t.registered ? (t.error.empty() ? "registered" : "registered; " + t.error) : (t.error.empty() ? "not registered yet" : t.error)});
    return s;
}

std::string HubReporter::scrub(std::string s) const
{
    // the token may be echoed by curl in an error
    if (!token_.empty())
        for (size_t p; (p = s.find(token_)) != std::string::npos;) s.replace(p, token_.size(), "<token>");
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    if (s.size() > 240) s.resize(240);
    return s;
}

std::string HubReporter::http(const std::string& method, const std::string& path, const std::string& body, int& code, std::string& resp)
{
    std::string url, token;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        url = url_;
        token = token_;
    }
    std::error_code ec;
    fs::path dir = fs::temp_directory_path(ec) / "airbandscan-hub";
    fs::create_directories(dir, ec);
    const std::string stem = "h" + std::to_string(nowMs()) + "-" + std::to_string(seq_++);
    fs::path cfgPath = dir / (stem + ".cfg"), bodyPath = dir / (stem + ".json");
    if (!body.empty())
    {
        std::ofstream b(bodyPath, std::ios::trunc | std::ios::binary);
        if (!b) return "cannot write a temporary file";
        b << body;
        b.close();
        fs::permissions(bodyPath, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);
    }
    {
        std::ofstream f(cfgPath, std::ios::trunc);
        if (!f) return "cannot write a temporary curl config";
        f.close();
        fs::permissions(cfgPath, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);   // before the token goes in
        std::ofstream g(cfgPath, std::ios::app);
        g << "url = " << curlQuote(url + path) << "\n";
        g << "request = " << curlQuote(method) << "\n";
        g << "header = \"Content-Type: application/json\"\n";
        if (!token.empty()) g << "header = " << curlQuote("Authorization: Bearer " + token) << "\n";   // config file, never the command line
        if (!body.empty()) g << "data-binary = " << curlQuote("@" + bodyPath.string()) << "\n";
        g << "write-out = \"\\n%{http_code}\"\n";
    }
    const std::string cmd = "curl -sS --connect-timeout 5 --max-time 12 -K \"" + cfgPath.string() + "\" 2>&1";
    std::string out;
    FILE* p = POPEN(cmd.c_str(), "r");
    if (!p)
    {
        fs::remove(cfgPath, ec);
        fs::remove(bodyPath, ec);
        return "cannot run curl";
    }
    char buf[2048];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, p)) > 0 && out.size() < 65536) out.append(buf, n);
    const int rc = PCLOSE(p);
    fs::remove(cfgPath, ec);
    fs::remove(bodyPath, ec);
    code = 0;
    resp = out;
    const size_t nl = out.rfind('\n');
    if (nl != std::string::npos)
    {
        code = std::atoi(out.c_str() + nl + 1);
        resp = out.substr(0, nl);
    }
    if (code >= 200 && code < 300) return "";
    if (code == 0)
    {
        std::string r = scrub(resp);
        if (r.empty()) r = "curl exited with code " + std::to_string(rc);
        return "Hub not reachable: " + r;
    }
    return "Hub answered HTTP " + std::to_string(code) + ": " + scrub(resp);
}

static std::string jsonStr(const std::string& body, const char* key)
{
    const std::string k = std::string("\"") + key + "\":";
    size_t p = body.find(k);
    if (p == std::string::npos) return "";
    p += k.size();
    while (p < body.size() && body[p] == ' ') ++p;
    if (p >= body.size() || body[p] != '"') return "";
    std::string out;
    for (++p; p < body.size() && body[p] != '"'; ++p)
    {
        if (body[p] == '\\' && p + 1 < body.size()) ++p;
        out += body[p];
    }
    return out;
}

std::string HubReporter::test(std::string& info)
{
    int code = 0;
    std::string resp;
    const std::string e = http("GET", "/api/v1/status", "", code, resp);
    if (!e.empty()) return e;
    const std::string v = jsonStr(resp, "version");
    const bool auth = resp.find("\"auth_enabled\":true") != std::string::npos;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        st_.hubVersion = v;
        st_.authEnabled = auth;
    }
    info = "RF Analytics Hub " + v + (auth ? " (authorization on)" : " (authorization off)");
    return "";
}

void HubReporter::worker()
{
    while (!stop_)
    {
        {
            std::unique_lock<std::mutex> lk(mtx_);
            cv_.wait_for(lk, std::chrono::seconds(1));
        }
        if (stop_) break;
        tick();
    }
}

void HubReporter::tick()
{
    Provider prov;
    int interval;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (!enabled_ || !provider_) return;
        prov = provider_;
        interval = intervalS_;
    }
    const int64_t now = nowMs();
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (now < backoffUntil_) return;
    }
    std::vector<HubSensor> sensors = prov();
    for (auto& s : sensors)
    {
        if (s.loMhz <= 0 || s.hiMhz <= s.loMhz) continue;   // never started: nothing to report
        Track t;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            t = track_[s.sensorId];
        }
        std::string err;
        bool netDown = false;
        int code = 0;
        std::string resp;
        if ((!t.registered || t.profile != s.calibration) && now - t.lastReg >= 30000)
        {
            t.lastReg = now;
            err = http("POST", "/api/v1/sensors/register", registerJson(s), code, resp);
            if (err.empty()) { t.registered = true; t.profile = s.calibration; t.error.clear(); }
            else { t.error = "register: " + err; netDown = code == 0; }
        }
        if (err.empty() && t.registered)
        {
            std::string sig = s.state + "|" + s.validity;
            for (auto& r : s.reasons) sig += "|" + r;
            sig += "|" + s.zonesSig;
            const bool change = sig != t.sig && now - t.lastTel >= 2000;
            if (change || now - t.lastTel >= (int64_t)interval * 1000)
            {
                err = http("POST", "/api/v1/telemetry", telemetryJson(s, isoTime(now), interval * 2.0), code, resp);
                if (err.empty()) { t.lastTel = now; t.lastBeat = now; t.sig = sig; t.error.clear(); }
                else { t.error = "telemetry: " + err; netDown = code == 0; }
                std::lock_guard<std::mutex> lk(mtx_);
                st_.lastTryMs = now;
                if (err.empty()) { ++st_.sent; st_.lastOkMs = now; st_.lastError.clear(); }
                else { ++st_.failed; st_.lastError = t.error; }
            }
            else if (now - t.lastBeat >= 30000)
            {
                err = http("POST", "/api/v1/sensors/" + safeId(s.sensorId) + "/heartbeat", "{}", code, resp);
                if (err.empty()) t.lastBeat = now;
                else { t.error = "heartbeat: " + err; netDown = code == 0; }
            }
        }
        else if (!err.empty())
        {
            std::lock_guard<std::mutex> lk(mtx_);
            st_.lastTryMs = now;
            ++st_.failed;
            st_.lastError = t.error;
        }
        {
            std::lock_guard<std::mutex> lk(mtx_);
            track_[s.sensorId] = t;
            if (netDown)
            {
                fails_ = std::min(fails_ + 1, 5);
                backoffUntil_ = now + std::min<int64_t>(120000, (int64_t)interval * 1000 << fails_);
                if (fails_ == 1) logWrite("[hub] %s", st_.lastError.c_str());
            }
            else if (err.empty()) fails_ = 0;
        }
        if (netDown) break;   // the others would fail the same way
    }
}
