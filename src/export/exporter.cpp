#include "export/exporter.h"

#include "export/zip_writer.h"
#include "util/log.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace
{
int64_t nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}
std::string trim(const std::string& s)
{
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
std::vector<std::string> split(const std::string& s)
{
    std::vector<std::string> v;
    std::stringstream ss(s);
    std::string it;
    while (std::getline(ss, it, ',')) {
        it = trim(it);
        if (!it.empty()) v.push_back(it);
    }
    return v;
}
bool toBool(const std::string& v) { return v == "1" || v == "true" || v == "yes" || v == "on"; }
std::string stamp(int64_t ms, const char* fmt)
{
    std::time_t t = (std::time_t)(ms / 1000);
    std::tm tm{};
    localtime_r(&t, &tm);
    char b[64];
    std::strftime(b, sizeof b, fmt, &tm);
    return b;
}
std::string csvQuote(const std::string& s)
{
    if (s.find_first_of(",\"\n") == std::string::npos) return s;
    std::string o = "\"";
    for (char c : s) { if (c == '"') o += '"'; o += c; }
    return o + "\"";
}
} // namespace

bool ExportProfile::parse(const std::string& name, const std::map<std::string, std::string>& kv, ExportProfile& out, std::string& err)
{
    ExportProfile p;
    p.name = name;
    auto num = [&](const std::string& k, const std::string& v, double lo, double hi, double& dst) {
        char* e = nullptr;
        double d = std::strtod(v.c_str(), &e);
        if (v.empty() || *e || d < lo || d > hi) { err = k + ": expected a number from " + std::to_string((int)lo) + " to " + std::to_string((int)hi); return false; }
        dst = d;
        return true;
    };
    for (auto& [k, v] : kv)
    {
        double d = 0;
        if (k == "lists") p.lists = split(v);
        else if (k == "rx") p.rx = split(v);
        else if (k == "kind")
        {
            if (v != "voice" && v != "voice+review" && v != "all") { err = "kind: expected voice, voice+review or all"; return false; }
            p.kind = v;
        }
        else if (k == "min_score") { if (!num(k, v, 0, 1, d)) return false; p.minScore = d; }
        else if (k == "time")
        {
            int h = -1, m = -1;
            char tail = 0;
            if (std::sscanf(v.c_str(), "%d:%d%c", &h, &m, &tail) != 2 || h < 0 || h > 23 || m < 0 || m > 59) { err = "time: expected HH:MM"; return false; }
            p.timeMin = h * 60 + m;
        }
        else if (k == "every_hours") { if (!num(k, v, 1, 168, d)) return false; p.everyHours = (int)d; }
        else if (k == "keep_dir") p.keepDir = toBool(v);
        else if (k == "telegram_chat") p.telegramChat = v;
        else if (k == "max_part_mb") { if (!num(k, v, 0.1, 49, d)) return false; p.maxPartMb = d; }
        else if (k == "with_meta") p.withMeta = toBool(v);
        else if (k == "delete_after") p.deleteAfter = toBool(v);
        else { err = "unknown export setting '" + k + "'"; return false; }
    }
    if (p.timeMin < 0 && p.everyHours <= 0) { err = "set time = HH:MM or every_hours = N"; return false; }
    if (!p.keepDir && p.telegramChat.empty()) { err = "nowhere to put the archive: keep_dir = 1 or telegram_chat"; return false; }
    out = p;
    return true;
}

ExportManager::ExportManager(RecordingStore& store, FreqRegistry& reg, TelegramNotifier& tg)
    : store_(store), reg_(reg), tg_(tg)
{
    th_ = std::thread([this] { worker(); });
}

ExportManager::~ExportManager()
{
    stop_ = true;
    cv_.notify_all();
    if (th_.joinable()) th_.join();
}

std::string ExportManager::stateDir(const std::string& exportsDir, const std::string& name)
{
    return (fs::path(exportsDir) / name).string();
}

void ExportManager::configure(const Config& c)
{
    std::vector<ExportProfile> ps;
    for (auto& s : c.exports)
    {
        ExportProfile p;
        std::string err;
        if (!ExportProfile::parse(s.name, s.over, p, err))
        {
            logWrite("[export] %s: %s", s.name.c_str(), err.c_str());
            continue;
        }
        ps.push_back(p);
    }
    std::lock_guard<std::mutex> lk(mtx_);
    profiles_ = ps;
    exportsDir_ = c.exportsDir;
    mp3Kbps_ = c.mp3Bitrate;
    std::map<std::string, Status> keep;
    for (auto& p : profiles_)
    {
        auto it = status_.find(p.name);
        keep[p.name] = it != status_.end() ? it->second : Status{};
        keep[p.name].name = p.name;
    }
    status_ = keep;
    cv_.notify_all();
}

std::vector<ExportManager::Status> ExportManager::status() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    std::vector<Status> v;
    for (auto& p : profiles_)
    {
        auto it = status_.find(p.name);
        if (it != status_.end()) v.push_back(it->second);
    }
    return v;
}

bool ExportManager::runNow(const std::string& name, std::string& err)
{
    std::lock_guard<std::mutex> lk(mtx_);
    for (auto& p : profiles_)
        if (p.name == name)
        {
            pending_.push_back(name);
            cv_.notify_all();
            return true;
        }
    err = "no such export profile (or its settings are invalid)";
    return false;
}

int64_t ExportManager::readCursor(const ExportProfile& p) const
{
    std::ifstream f(fs::path(stateDir(exportsDir_, p.name)) / ".state");
    std::string line;
    int64_t cur = 0;
    while (std::getline(f, line))
        if (line.rfind("cursor_ms=", 0) == 0) cur = std::atoll(line.c_str() + 10);
    return cur;
}

void ExportManager::writeCursor(const ExportProfile& p, int64_t cursorMs, int64_t runMs) const
{
    std::error_code ec;
    fs::create_directories(stateDir(exportsDir_, p.name), ec);
    std::ofstream f(fs::path(stateDir(exportsDir_, p.name)) / ".state", std::ios::trunc);
    f << "cursor_ms=" << cursorMs << "\nlast_run_ms=" << runMs << "\n";
}

bool ExportManager::due(const ExportProfile& p, const Status& st, int64_t now) const
{
    if (st.lastAttemptMs && st.lastError.size() && now - st.lastAttemptMs < 10 * 60 * 1000) return false; // retry later
    int64_t last = st.lastRunMs;
    if (!last)
    {
        std::ifstream f(fs::path(stateDir(exportsDir_, p.name)) / ".state");
        std::string line;
        while (std::getline(f, line))
            if (line.rfind("last_run_ms=", 0) == 0) last = std::atoll(line.c_str() + 12);
    }
    if (p.everyHours > 0) return now - last >= (int64_t)p.everyHours * 3600000LL;
    // daily at HH:MM local time: due once the time has passed and no successful run since then
    std::time_t t = (std::time_t)(now / 1000);
    std::tm tm{};
    localtime_r(&t, &tm);
    tm.tm_hour = p.timeMin / 60;
    tm.tm_min = p.timeMin % 60;
    tm.tm_sec = 0;
    int64_t todayAt = (int64_t)std::mktime(&tm) * 1000;
    if (now < todayAt) return false;
    return last < todayAt;
}

std::string ExportManager::run(const ExportProfile& p, int64_t fromMs, int64_t toMs, Status& st)
{
    std::string dir, exportsDir;
    int kbps;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        exportsDir = exportsDir_;
        kbps = mp3Kbps_;
    }
    dir = stateDir(exportsDir, p.name);
    std::error_code ec;
    fs::create_directories(dir, ec);

    // 1. what goes into the archive
    std::vector<RecordingInfo> sel;
    int skipped = 0;
    for (auto& r : store_.between(fromMs, toMs))
    {
        const bool kindOk = p.kind == "all" || r.voice || (p.kind == "voice+review" && r.doubtful);
        if (!kindOk || r.score < p.minScore) continue;
        if (!p.lists.empty() && !reg_.inLists(r.freqHz, p.lists)) continue;
        if (!p.rx.empty() && std::find(p.rx.begin(), p.rx.end(), r.rx.empty() ? "main" : r.rx) == p.rx.end()) continue;
        std::string e;
        if (!store_.ensureMp3(r.id, kbps, e) || !fs::exists(store_.path(r.id, ".mp3"))) { ++skipped; continue; }
        sel.push_back(r);
    }
    st.lastCalls = (int)sel.size();
    st.lastParts = 0;
    st.lastBytes = 0;
    if (skipped) logWrite("[export] %s: %d recordings without an MP3 were left out", p.name.c_str(), skipped);
    if (sel.empty()) { st.lastFile.clear(); return ""; }

    // 2. split into parts
    const uint64_t maxBytes = (uint64_t)(p.maxPartMb * 1048576.0);
    std::vector<std::vector<size_t>> parts(1);
    uint64_t cur = 0;
    for (size_t i = 0; i < sel.size(); ++i)
    {
        std::error_code e2;
        uint64_t sz = (uint64_t)fs::file_size(store_.path(sel[i].id, ".mp3"), e2) + 300;
        if (!parts.back().empty() && (cur + sz > maxBytes || parts.back().size() >= 50000))
        {
            parts.emplace_back();
            cur = 0;
        }
        parts.back().push_back(i);
        cur += sz;
    }

    // 3. write the archives
    const std::string base = p.name + "_" + stamp(fromMs, "%Y%m%d-%H%M") + "_to_" + stamp(toMs, "%Y%m%d-%H%M");
    std::vector<std::string> files;
    std::string result;
    for (size_t pi = 0; pi < parts.size(); ++pi)
    {
        std::string fname = base + (parts.size() > 1 ? "_part" + std::to_string(pi + 1) + "of" + std::to_string(parts.size()) : "") + ".zip";
        std::string path = (fs::path(dir) / fname).string();
        std::string tmp = path + ".part";
        ZipWriter z;
        std::string e;
        if (!z.open(tmp, e)) return e;
        std::ostringstream idx;
        idx << "time,freq_mhz,label,receiver,duration_s,score,class,file\n";
        for (size_t i : parts[pi])
        {
            auto& r = sel[i];
            const std::string day = stamp(r.startMs, "%Y-%m-%d");
            const std::string inzip = day + "/" + r.id + ".mp3";
            if (!z.addFile(inzip, store_.path(r.id, ".mp3"), e)) { fs::remove(tmp, ec); return e; }
            if (p.withMeta) z.addFile(day + "/" + r.id + ".meta", store_.path(r.id, ".meta"), e);
            char b[200];
            std::snprintf(b, sizeof b, "%s,%.4f,", stamp(r.startMs, "%Y-%m-%d %H:%M:%S").c_str(), r.freqHz / 1e6);
            idx << b << csvQuote(r.label) << ',' << csvQuote(r.rx.empty() ? "main" : r.rx) << ',';
            std::snprintf(b, sizeof b, "%.1f,%.2f,%s,", r.durationMs / 1000.0, r.score, r.voice ? "voice" : r.doubtful ? "review" : "other");
            idx << b << inzip << "\n";
        }
        if (!z.addData("index.csv", idx.str(), nowMs(), e) || !z.close(e)) { fs::remove(tmp, ec); return e; }
        fs::rename(tmp, path, ec);
        if (ec) return "cannot rename the archive: " + ec.message();
        files.push_back(path);
        st.lastBytes += (uint64_t)fs::file_size(path, ec);
        st.lastFile = path;
    }
    st.lastParts = (int)files.size();

    // 4. Telegram
    std::string failure;
    if (!p.telegramChat.empty())
    {
        for (size_t i = 0; i < files.size(); ++i)
        {
            std::string cap = "AirBandScan export " + p.name + ": " + std::to_string(sel.size()) + " calls, " +
                              stamp(fromMs, "%Y-%m-%d %H:%M") + " - " + stamp(toMs, "%Y-%m-%d %H:%M") +
                              (files.size() > 1 ? " (part " + std::to_string(i + 1) + "/" + std::to_string(files.size()) + ")" : "");
            std::string e = tg_.sendDocumentTo(p.telegramChat, files[i], fs::path(files[i]).filename().string(), cap);
            if (!e.empty()) { failure = "Telegram: " + e; break; }
        }
    }
    if (!p.keepDir || !failure.empty())   // after a failure the archives are rebuilt by the retry
        for (auto& f : files) fs::remove(f, ec);
    if (!failure.empty()) return failure;

    // 5. everything is delivered: free the disk when asked to
    if (p.deleteAfter)
    {
        int n = 0;
        for (auto& r : sel)
        {
            RecordingInfo cur;
            if (store_.get(r.id, cur) && !cur.keep && store_.remove(r.id)) ++n;
        }
        logWrite("[export] %s: %d exported recordings deleted", p.name.c_str(), n);
    }
    return "";
}

void ExportManager::worker()
{
    while (!stop_)
    {
        std::vector<ExportProfile> todo;
        {
            std::unique_lock<std::mutex> lk(mtx_);
            cv_.wait_for(lk, std::chrono::seconds(20), [&] { return stop_.load() || !pending_.empty(); });
            if (stop_) return;
            const int64_t now = nowMs();
            std::vector<std::string> forced;
            forced.swap(pending_);
            for (auto& p : profiles_)
            {
                bool force = std::find(forced.begin(), forced.end(), p.name) != forced.end();
                if (force || due(p, status_[p.name], now)) todo.push_back(p);
            }
        }
        for (auto& p : todo)
        {
            // calls still being recorded (and not yet in the store) start before this margin
            const int64_t to = nowMs() - 5 * 60 * 1000;
            int64_t from = readCursor(p);
            if (!from) from = to - (p.everyHours > 0 ? (int64_t)p.everyHours * 3600000LL : 86400000LL);
            Status st;
            {
                std::lock_guard<std::mutex> lk(mtx_);
                st = status_[p.name];
                st.running = true;
                status_[p.name] = st;
            }
            std::string err = run(p, from, to, st);
            const int64_t now = nowMs();
            st.running = false;
            st.lastAttemptMs = now;
            ++st.runs;
            st.lastError = err;
            if (err.empty())
            {
                st.lastRunMs = now;
                writeCursor(p, to, now);
                logWrite("[export] %s: %d calls, %d archive(s), %.1f MB", p.name.c_str(), st.lastCalls, st.lastParts, st.lastBytes / 1048576.0);
            }
            else
            {
                ++st.failures;
                logWrite("[export] %s failed: %s (retry in 10 minutes)", p.name.c_str(), err.c_str());
            }
            std::lock_guard<std::mutex> lk(mtx_);
            if (status_.count(p.name)) status_[p.name] = st;
        }
    }
}
