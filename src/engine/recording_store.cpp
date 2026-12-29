#include "engine/recording_store.h"
#include "engine/signal_types.h"

#include "audio/audio_files.h"
#include "util/log.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>

namespace fs = std::filesystem;

namespace {

bool validId(const std::string& id)
{
    // YYYYMMDD-HHMMSS-mmm-FFFFFFF[-n]
    if (id.size() < 20 || id.size() > 40) return false;
    for (char c : id)
        if (!((c >= '0' && c <= '9') || c == '-')) return false;
    return true;
}

std::string dayDir(const std::string& id)
{
    // "20261014-..." -> "2026-10-14"
    return id.substr(0, 4) + "-" + id.substr(4, 2) + "-" + id.substr(6, 2);
}

int64_t nowMs()
{
    return (int64_t)std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch()).count();
}

} // namespace

void RecordingStore::setRoot(const std::string& dir)
{
    std::lock_guard<std::mutex> lk(mtx_);
    root_ = dir;
}

std::string RecordingStore::root() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    return root_;
}

std::string RecordingStore::makeId(int64_t startMs, double freqHz)
{
    std::lock_guard<std::mutex> lk(mtx_);
    std::time_t t = (std::time_t)(startMs / 1000);
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char ts[32];
    std::strftime(ts, sizeof(ts), "%Y%m%d-%H%M%S", &tm);
    char id[64];
    std::snprintf(id, sizeof(id), "%s-%03d-%07lld", ts, (int)(startMs % 1000),
                  (long long)std::llround(freqHz / 1000.0));
    std::string base = id;
    std::string out = base;
    for (int n = 1; reserved_.count(out) || fs::exists(fs::path(root_) / dayDir(out) / (out + ".meta")); ++n)
        out = base + "-" + std::to_string(n);
    reserved_.insert(out);
    return out;
}

std::string RecordingStore::path(const std::string& id, const char* ext) const
{
    if (!validId(id)) return "";
    std::lock_guard<std::mutex> lk(mtx_);
    return (fs::path(root_) / dayDir(id) / (id + ext)).string();
}

bool RecordingStore::writeMeta(const RecordingInfo& r)
{
    fs::path p = fs::path(root_) / dayDir(r.id) / (r.id + ".meta");
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::trunc);
    if (!f) return false;
    char b[64];
    f << "id=" << r.id << "\n";
    f << "start_ms=" << r.startMs << "\n";
    f << "duration_ms=" << r.durationMs << "\n";
    std::snprintf(b, sizeof(b), "%.1f", r.freqHz);       f << "freq_hz=" << b << "\n";
    std::snprintf(b, sizeof(b), "%.1f", r.peakDb);       f << "peak_db=" << b << "\n";
    std::snprintf(b, sizeof(b), "%.1f", r.levelDbfs);    f << "level_dbfs=" << b << "\n";
    f << "voice=" << (r.voice ? 1 : 0) << "\n";
    f << "manual=" << (r.manual ? 1 : 0) << "\n";
    std::snprintf(b, sizeof(b), "%.3f", r.score);        f << "score=" << b << "\n";
    std::snprintf(b, sizeof(b), "%.3f", r.voicedFrac);   f << "voiced_frac=" << b << "\n";
    std::snprintf(b, sizeof(b), "%.2f", r.levelSpreadDb); f << "level_spread_db=" << b << "\n";
    std::snprintf(b, sizeof(b), "%.3f", r.modDepth);     f << "mod_depth=" << b << "\n";
    f << "keep=" << (r.keep ? 1 : 0) << "\n";
    f << "doubtful=" << (r.doubtful ? 1 : 0) << "\n";
    f << "rule_voice=" << (r.ruleVoice ? 1 : 0) << "\n";
    f << "reason=" << r.reason << "\n";
    f << "rx=" << r.rx << "\n";
    f << "hf_ratio=" << r.hfRatio << "\nflatness=" << r.flatness << "\nsteady_frac=" << r.steadyFrac << "\n";
    if (r.bw6Hz >= 0) f << "bw6_hz=" << r.bw6Hz << "\nbw15_hz=" << r.bw15Hz << "\n";
    if (r.jamDb >= 0) f << "jam_db=" << r.jamDb << "\n";
    if (!r.digClass.empty()) f << "dig_class=" << r.digClass << "\n";
    if (r.vadFrac >= 0)
        f << "vad_frac=" << r.vadFrac << "\nvad_lead_ms=" << r.vadLeadMs << "\nvad_tail_ms=" << r.vadTailMs
          << "\nvad_pause_ms=" << r.vadPauseMs << (r.snrDb >= 0 ? "\nsnr_db=" + std::to_string(r.snrDb) : std::string()) << "\nvad_engine=" << r.vadEngine << "\n";
    if (!r.sigType.empty())
    {
        auto one = [](std::string s) { for (auto& ch : s) if (ch == '\n' || ch == '\r') ch = ' '; return s; };
        f << "sig_type=" << one(r.sigType) << "\nsig_state=" << one(r.sigState) << "\nsig_source=" << one(r.sigSource) << "\nsig_note=" << one(r.sigNote) << "\n";
    }
    { std::string l = r.label; for (auto& ch : l) if (ch == '\n' || ch == '\r') ch = ' '; f << "label=" << l << "\n"; }
    return (bool)f;
}

void RecordingStore::load()
{
    std::lock_guard<std::mutex> lk(mtx_);
    items_.clear();
    std::error_code ec;
    if (!fs::exists(root_, ec))
    {
        ++version_;
        return;
    }
    for (auto it = fs::recursive_directory_iterator(root_, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
    {
        if (!it->is_regular_file() || it->path().extension() != ".meta") continue;
        std::ifstream f(it->path());
        std::map<std::string, std::string> kv;
        std::string line;
        while (std::getline(f, line))
        {
            size_t eq = line.find('=');
            if (eq != std::string::npos) kv[line.substr(0, eq)] = line.substr(eq + 1);
        }
        RecordingInfo r;
        r.id = kv["id"];
        if (!validId(r.id)) continue;
        auto num = [&](const char* k) { return std::atof(kv[k].c_str()); };
        r.startMs = std::atoll(kv["start_ms"].c_str());
        r.durationMs = (int)num("duration_ms");
        r.freqHz = num("freq_hz");
        r.peakDb = num("peak_db");
        r.levelDbfs = num("level_dbfs");
        r.voice = kv["voice"] == "1";
        r.manual = kv["manual"] == "1";
        r.score = num("score");
        r.voicedFrac = num("voiced_frac");
        r.levelSpreadDb = num("level_spread_db");
        r.modDepth = num("mod_depth");
        r.reason = kv["reason"];
        r.label = kv["label"];
        r.rx = kv["rx"];
        r.hfRatio = kv.count("hf_ratio") ? std::atof(kv["hf_ratio"].c_str()) : -1;
        r.flatness = kv.count("flatness") ? std::atof(kv["flatness"].c_str()) : -1;
        r.steadyFrac = kv.count("steady_frac") ? std::atof(kv["steady_frac"].c_str()) : -1;
        r.vadFrac = kv.count("vad_frac") ? std::atof(kv["vad_frac"].c_str()) : -1;
        r.vadLeadMs = kv.count("vad_lead_ms") ? std::atoi(kv["vad_lead_ms"].c_str()) : 0;
        r.vadTailMs = kv.count("vad_tail_ms") ? std::atoi(kv["vad_tail_ms"].c_str()) : 0;
        r.vadPauseMs = kv.count("vad_pause_ms") ? std::atoi(kv["vad_pause_ms"].c_str()) : 0;
        r.snrDb = kv.count("snr_db") ? std::atof(kv["snr_db"].c_str()) : -1;
        r.vadEngine = kv["vad_engine"];
        r.bw6Hz = kv.count("bw6_hz") ? std::atof(kv["bw6_hz"].c_str()) : -1;
        r.bw15Hz = kv.count("bw15_hz") ? std::atof(kv["bw15_hz"].c_str()) : -1;
        r.digClass = kv["dig_class"];
        r.jamDb = kv.count("jam_db") ? std::atof(kv["jam_db"].c_str()) : -1;
        r.keep = kv["keep"] == "1";
        r.sigType = kv["sig_type"]; r.sigState = kv["sig_state"]; r.sigSource = kv["sig_source"]; r.sigNote = kv["sig_note"];
        r.doubtful = kv["doubtful"] == "1" && !r.voice;
        r.ruleVoice = kv["rule_voice"] == "1";
        fs::path base = it->path().parent_path() / r.id;
        r.hasMp3 = fs::exists(base.string() + ".mp3");
        r.hasSpg = fs::exists(base.string() + ".spg");
        r.hasWav = fs::exists(base.string() + ".wav");
        r.bytes = sizeOnDisk(r.id);
        items_.push_back(std::move(r));
    }
    std::sort(items_.begin(), items_.end(),
              [](const RecordingInfo& a, const RecordingInfo& b) { return a.startMs > b.startMs; });
    ++version_;
    logWrite("[store] %d recordings indexed in %s", (int)items_.size(), root_.c_str());
}

void RecordingStore::add(const RecordingInfo& r)
{
    std::function<void(const RecordingInfo&)> cb;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        cb = onAdd_;
    }
    addLocked(r);
    if (cb) cb(r);
}

void RecordingStore::addLocked(const RecordingInfo& r)
{
    std::lock_guard<std::mutex> lk(mtx_);
    reserved_.erase(r.id);
    added_[r.rx][r.voice ? 0 : r.doubtful ? 1 : 2]++;
    writeMeta(r);
    auto pos = std::find_if(items_.begin(), items_.end(),
                            [&](const RecordingInfo& x) { return x.startMs <= r.startMs; });
    RecordingInfo stored = r;
    stored.bytes = sizeOnDisk(r.id);
    items_.insert(pos, stored);
    ++version_;
}

bool RecordingStore::get(const std::string& id, RecordingInfo& out)
{
    std::lock_guard<std::mutex> lk(mtx_);
    for (auto& r : items_)
        if (r.id == id) { out = r; return true; }
    return false;
}

std::vector<RecordingInfo> RecordingStore::list(const Query& q, int& total)
{
    std::lock_guard<std::mutex> lk(mtx_);
    std::vector<RecordingInfo> out;
    total = 0;
    for (auto& r : items_)
    {
        if (!inKind(r, q.kind)) continue;
        if (q.freqHz > 0 && std::fabs(r.freqHz - q.freqHz) > 3000.0) continue;
        if (q.sinceMs > 0 && r.startMs < q.sinceMs) continue;
        if (!q.day.empty() && dayDir(r.id) != q.day) continue;
        if (q.sort == 0)
        {
            if (total >= q.offset && (int)out.size() < q.limit) out.push_back(r);
            ++total;
        }
        else
        {
            out.push_back(r);
            ++total;
        }
    }
    if (q.sort != 0)
    {
        std::stable_sort(out.begin(), out.end(),
                         [](const RecordingInfo& a, const RecordingInfo& b) { return a.score > b.score; });
        size_t from = std::min(out.size(), (size_t)std::max(0, q.offset));
        size_t to = std::min(out.size(), from + (size_t)std::max(0, q.limit));
        out = std::vector<RecordingInfo>(out.begin() + from, out.begin() + to);
    }
    return out;
}

bool RecordingStore::inKind(const RecordingInfo& r, int kind)
{
    switch (kind)
    {
    case 1: return r.voice;
    case 2: return !r.voice && !r.doubtful;
    case 3: return !r.voice && r.doubtful;
    default: return true;
    }
}

bool RecordingStore::removeLocked(const std::string& id)
{
    auto it = std::find_if(items_.begin(), items_.end(), [&](const RecordingInfo& r) { return r.id == id; });
    if (it == items_.end()) return false;
    fs::path dir = fs::path(root_) / dayDir(id);
    std::error_code ec;
    for (const char* ext : {".wav", ".mp3", ".spg", ".peaks", ".meta"})
        fs::remove(dir / (id + ext), ec);
    if (fs::is_empty(dir, ec)) fs::remove(dir, ec);
    items_.erase(it);
    ++version_;
    return true;
}

std::vector<RecordingInfo> RecordingStore::between(int64_t fromMs, int64_t toMs)
{
    std::vector<RecordingInfo> out;
    std::lock_guard<std::mutex> lk(mtx_);
    for (auto it = items_.rbegin(); it != items_.rend(); ++it)   // items_ is newest first
        if (it->startMs > fromMs && it->startMs <= toMs) out.push_back(*it);
    return out;
}

bool RecordingStore::remove(const std::string& id)
{
    if (!validId(id)) return false;
    std::lock_guard<std::mutex> lk(mtx_);
    return removeLocked(id);
}

bool RecordingStore::setVoice(const std::string& id, bool voice)
{
    std::lock_guard<std::mutex> lk(mtx_);
    for (auto& r : items_)
        if (r.id == id)
        {
            r.voice = voice;
            r.doubtful = false;   // the user has decided
            r.ruleVoice = false;
            r.manual = true;
            r.reason = voice ? "marked as voice by user" : "marked as not voice by user";
            writeMeta(r);
            ++version_;
            return true;
        }
    return false;
}

std::string RecordingStore::peaksOf(const std::vector<int16_t>& pcm)
{
    const size_t n = 220;
    std::string peaks(n, '\0');
    for (size_t i = 0; i < n && !pcm.empty(); i++)
    {
        size_t a = i * pcm.size() / n, b = (i + 1) * pcm.size() / n;
        int m = 0;
        for (size_t k = a; k < b; k++) m = std::max(m, std::abs((int)pcm[k]));
        peaks[i] = (char)std::min(255, (m * 255 + 16383) / 32767);
    }
    return peaks;
}

uint64_t RecordingStore::applyWavPolicy(bool mp3Only, int wavDays, int* removed)
{
    if (removed) *removed = 0;
    if (!mp3Only && wavDays <= 0) return 0;
    const int64_t cutoff = nowMs() - (int64_t)wavDays * 86400000LL;
    uint64_t freed = 0;
    int n = 0;
    std::lock_guard<std::mutex> lk(mtx_);
    for (auto& r : items_)
    {
        if (!r.voice || !r.hasMp3 || !r.hasWav || r.keep) continue;
        if (!mp3Only && r.startMs >= cutoff) continue;
        fs::path dir = fs::path(root_) / dayDir(r.id);
        std::error_code ec;
        // never remove the WAV unless the MP3 is really there
        if (fs::file_size(dir / (r.id + ".mp3"), ec) == 0 || ec) continue;
        const fs::path wav = dir / (r.id + ".wav"), pk = dir / (r.id + ".peaks");
        if (!fs::exists(pk, ec))
        {
            std::vector<int16_t> pcm;
            int rate = 0;
            if (readWav16(wav.string(), pcm, rate))
                if (std::ofstream f(pk, std::ios::binary | std::ios::trunc); f) { std::string p = peaksOf(pcm); f.write(p.data(), (std::streamsize)p.size()); }
        }
        const uint64_t sz = (uint64_t)fs::file_size(wav, ec);
        if (fs::remove(wav, ec))
        {
            freed += sz;
            ++n;
            r.hasWav = false;
            r.bytes = sizeOnDisk(r.id);
        }
    }
    if (n) ++version_;
    if (removed) *removed = n;
    return freed;
}

bool RecordingStore::ensureMp3(const std::string& id, int kbps, std::string& err)
{
    std::string wav = path(id, ".wav"), mp3 = path(id, ".mp3");
    if (wav.empty()) { err = "bad id"; return false; }
    if (fs::exists(mp3)) return true;
    if (!wavToMp3(wav, mp3, kbps, err)) return false;
    std::lock_guard<std::mutex> lk(mtx_);
    for (auto& r : items_)
        if (r.id == id)
        {
            r.hasMp3 = true;
            r.bytes = sizeOnDisk(id);
        }
    ++version_;
    return true;
}

uint64_t RecordingStore::sizeOnDisk(const std::string& id) const
{
    uint64_t total = 0;
    fs::path dir = fs::path(root_) / dayDir(id);
    for (const char* ext : {".wav", ".mp3", ".spg", ".peaks", ".meta"})
    {
        std::error_code ec;
        auto n = fs::file_size(dir / (id + ext), ec);
        if (!ec) total += (uint64_t)n;
    }
    return total;
}

uint64_t RecordingStore::totalBytes() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    uint64_t total = 0;
    for (auto& r : items_) total += r.bytes;
    return total;
}

bool RecordingStore::setSignal(const std::string& id, const std::string& type, const std::string& source, const std::string& note, const std::string& state, std::string& err)
{
    if (!type.empty() && !sigtypes::validType(type)) { err = "unknown signal type"; return false; }
    if (!source.empty() && !sigtypes::validSource(source)) { err = "unknown source"; return false; }
    if (!type.empty() && state != "confirmed" && state != "rejected") { err = "state must be confirmed or rejected"; return false; }
    std::lock_guard<std::mutex> lk(mtx_);
    for (auto& r : items_)
        if (r.id == id)
        {
            if (!type.empty() && (r.voice || r.ruleVoice)) { err = "voice recordings are never labelled for the dataset"; return false; }
            r.sigType = type;
            r.sigState = type.empty() ? "" : state;
            r.sigSource = type.empty() ? "" : (source.empty() ? "unknown" : source);
            r.sigNote = type.empty() ? "" : note.substr(0, 300);
            writeMeta(r);
            ++version_;
            return true;
        }
    err = "not found";
    return false;
}

bool RecordingStore::setKeep(const std::string& id, bool keep)
{
    std::lock_guard<std::mutex> lk(mtx_);
    for (auto& r : items_)
        if (r.id == id)
        {
            r.keep = keep;
            writeMeta(r);
            ++version_;
            return true;
        }
    return false;
}

int RecordingStore::cleanup(int retentionDays, uint64_t maxBytes)
{
    if (retentionDays <= 0 && maxBytes == 0) return 0;
    const int64_t cutoff = nowMs() - (int64_t)retentionDays * 86400000LL;
    std::lock_guard<std::mutex> lk(mtx_);
    uint64_t total = 0;
    for (auto& r : items_) total += r.bytes;

    // items_ is newest first, so walk it backwards: oldest go first.
    std::vector<std::string> doomed;
    int aged = 0;
    for (auto it = items_.rbegin(); it != items_.rend(); ++it)
    {
        if (it->keep) continue;
        const bool old = retentionDays > 0 && it->startMs < cutoff;
        const bool over = maxBytes > 0 && total > maxBytes;
        if (!old && !over) continue;
        if (old) ++aged;
        total -= it->bytes;
        doomed.push_back(it->id);
    }
    for (auto& id : doomed) removeLocked(id);
    if (maxBytes > 0 && total > maxBytes)
        logWrite("[store] WARNING: recordings marked Keep alone exceed the size limit; "
                 "new recordings will be deleted. Raise max_storage_gb or move kept files out.");
    if (!doomed.empty())
        logWrite("[store] rotation: removed %d recordings (%d by age, %d by size)",
                 (int)doomed.size(), aged, (int)doomed.size() - aged);
    return (int)doomed.size();
}

int RecordingStore::cleanupOther(int maxCount, uint64_t maxBytes)
{
    if (maxCount <= 0 && maxBytes == 0) return 0;
    std::lock_guard<std::mutex> lk(mtx_);
    int n = 0;
    uint64_t bytes = 0;
    for (auto& r : items_)
        if (!r.voice && !r.doubtful) { ++n; bytes += r.bytes; }
    std::vector<std::string> doomed;
    for (auto it = items_.rbegin(); it != items_.rend(); ++it)   // newest first in items_: walk backwards, oldest go first
    {
        const bool over = (maxCount > 0 && n > maxCount) || (maxBytes > 0 && bytes > maxBytes);
        if (!over) break;
        if (it->voice || it->doubtful) continue;
        if (it->keep || !it->sigType.empty()) continue;   // stays, and keeps counting in the class
        --n;
        bytes -= it->bytes;
        doomed.push_back(it->id);
    }
    for (auto& id : doomed) removeLocked(id);
    if (!doomed.empty()) logWrite("[store] Spectrum & undecoded limit: removed %d of the oldest non-voice recordings", (int)doomed.size());
    return (int)doomed.size();
}

void RecordingStore::counts(int& voice, int& other, int& review)
{
    std::lock_guard<std::mutex> lk(mtx_);
    voice = other = review = 0;
    for (auto& r : items_)
    {
        if (r.voice) ++voice;
        else if (r.doubtful) ++review;
        else ++other;
    }
}

std::vector<std::pair<double, int>> RecordingStore::frequencies(int kind)
{
    std::lock_guard<std::mutex> lk(mtx_);
    std::map<long long, int> m;
    for (auto& r : items_)
        if (inKind(r, kind)) m[std::llround(r.freqHz / 100.0)]++;
    std::vector<std::pair<double, int>> out;
    for (auto& [k, n] : m) out.push_back({k * 100.0, n});
    return out;
}

std::vector<std::pair<std::string, int>> RecordingStore::days(int kind)
{
    std::lock_guard<std::mutex> lk(mtx_);
    std::map<std::string, int, std::greater<std::string>> m;
    for (auto& r : items_)
        if (inKind(r, kind)) m[dayDir(r.id)]++;
    return std::vector<std::pair<std::string, int>>(m.begin(), m.end());
}

std::vector<RecordingStore::FreqStat> RecordingStore::freqTable()
{
    std::lock_guard<std::mutex> lk(mtx_);
    std::map<long long, FreqStat> m;
    for (auto& r : items_)
    {
        FreqStat& s = m[std::llround(r.freqHz / 100.0)];
        s.freqHz = std::llround(r.freqHz / 100.0) * 100.0;
        if (r.voice) ++s.voice;
        else if (r.doubtful) ++s.doubtful;
        else ++s.other;
        s.durationMs += r.durationMs;
        s.scoreSum += r.score;
        s.lastMs = std::max(s.lastMs, r.startMs);
        if (r.keep) ++s.kept;
        if (r.vadFrac >= 0) { ++s.vadN; s.vadSum += r.vadFrac; }
        if (r.bw6Hz >= 0) { ++s.bwN; s.bw6Sum += r.bw6Hz; }
        if (!r.digClass.empty()) { ++s.digN; ++s.digClasses[r.digClass]; }
        if (r.hfRatio >= 0 && r.flatness >= 0 && r.steadyFrac >= 0)
        {
            ++s.featN;
            s.hfSum += r.hfRatio;
            s.flatSum += r.flatness;
            s.steadySum += r.steadyFrac;
        }
    }
    std::vector<FreqStat> out;
    for (auto& [k, s] : m) out.push_back(s);
    return out;
}

std::map<std::string, RecordingStore::RxCounts> RecordingStore::byReceiver()
{
    std::lock_guard<std::mutex> lk(mtx_);
    std::map<std::string, RxCounts> m;
    for (auto& r : items_)
    {
        RxCounts& c = m[r.rx];
        if (r.voice) ++c.voice;
        else if (r.doubtful) ++c.doubtful;
        else ++c.other;
    }
    for (auto& [rx, a] : added_)
    {
        RxCounts& c = m[rx];
        c.addedVoice = a[0];
        c.addedDoubtful = a[1];
        c.addedOther = a[2];
    }
    return m;
}

std::map<std::string, std::pair<double, int>> RecordingStore::snrByReceiver(int64_t sinceMs)
{
    std::lock_guard<std::mutex> lk(mtx_);
    std::map<std::string, std::pair<double, int>> m;
    for (auto& r : items_)
        if (r.voice && r.snrDb >= 0 && r.startMs >= sinceMs)
        {
            auto& e = m[r.rx];
            e.first += r.snrDb;
            ++e.second;
        }
    for (auto& [rx, e] : m) e.first /= e.second;
    return m;
}

int RecordingStore::removeByFreq(double freqHz, double tolHz, int kind)
{
    std::lock_guard<std::mutex> lk(mtx_);
    std::vector<std::string> doomed;
    for (auto& r : items_)
        if (!r.keep && inKind(r, kind) && std::fabs(r.freqHz - freqHz) <= tolHz) doomed.push_back(r.id);
    for (auto& id : doomed) removeLocked(id);
    return (int)doomed.size();
}

int RecordingStore::markVoiceByFreq(double freqHz, double tolHz)
{
    std::lock_guard<std::mutex> lk(mtx_);
    int n = 0;
    for (auto& r : items_)
    {
        if (r.voice || std::fabs(r.freqHz - freqHz) > tolHz) continue;
        r.voice = true;
        r.doubtful = false;
        r.ruleVoice = true;
        r.reason = "voice by frequency rule; classifier: " + r.reason;
        writeMeta(r);
        ++n;
    }
    if (n) ++version_;
    return n;
}
