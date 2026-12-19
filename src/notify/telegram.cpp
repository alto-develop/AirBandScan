#include "notify/telegram.h"

#include "util/log.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>

#ifdef _WIN32
#define POPEN _popen
#define PCLOSE _pclose
#else
#define POPEN popen
#define PCLOSE pclose
#endif

namespace fs = std::filesystem;

static int64_t nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

static std::vector<std::string> splitNames(const std::string& s)
{
    std::vector<std::string> out;
    std::string cur;
    for (char ch : s + ",")
    {
        if (ch == ',' || ch == ';' || ch == ' ')
        {
            if (!cur.empty()) out.push_back(cur);
            cur.clear();
        }
        else cur += ch;
    }
    return out;
}

TelegramNotifier::Settings TelegramNotifier::Settings::from(const Config& c)
{
    Settings s;
    s.enabled = c.telegramEnabled && !c.telegramToken.empty() && !c.telegramChat.empty();
    s.token = c.telegramToken;
    s.chat = c.telegramChat;
    s.filter = c.telegramFilter;
    s.apiUrl = c.telegramApiUrl;
    s.proxy = c.telegramProxy;
    while (!s.apiUrl.empty() && s.apiUrl.back() == '/') s.apiUrl.pop_back();
    s.lists = splitNames(c.telegramLists);
    s.minScore = c.telegramMinScore;
    s.minDurationS = c.telegramMinDurationS;
    s.perMin = std::max(1, c.telegramPerMin);
    s.image = c.telegramImage;
    s.mp3Kbps = c.mp3Bitrate;
    return s;
}

TelegramNotifier::TelegramNotifier(RecordingStore& store, FreqRegistry& reg) : store_(store), reg_(reg)
{
    th_ = std::thread([this] { worker(); });
}

TelegramNotifier::~TelegramNotifier()
{
    stop_ = true;
    cv_.notify_all();
    if (th_.joinable()) th_.join();
}

void TelegramNotifier::configure(const Config& c)
{
    std::lock_guard<std::mutex> lk(mtx_);
    set_ = Settings::from(c);
    stats_.enabled = set_.enabled;
    if (!set_.enabled) queue_.clear();
}

TelegramNotifier::Stats TelegramNotifier::stats() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    return stats_;
}

bool TelegramNotifier::matches(const Settings& s, const RecordingInfo& r, const FreqRegistry& reg)
{
    if (r.voice) {}
    else if (r.doubtful) { if (s.filter == "voice") return false; }
    else if (s.filter != "all") return false;
    if (r.score < s.minScore) return false;
    if (r.durationMs < s.minDurationS * 1000.0) return false;
    if (!s.lists.empty() && !reg.inLists(r.freqHz, s.lists)) return false;
    return true;
}

void TelegramNotifier::onRecording(const RecordingInfo& r)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (!set_.enabled) return;
    if (!matches(set_, r, reg_))
    {
        ++stats_.filtered;
        return;
    }
    // Rate limit: calls per minute; the rest is counted and announced later.
    const int64_t now = nowMs();
    while (!sentAt_.empty() && now - sentAt_.front() > 60000) sentAt_.pop_front();
    if ((int)(sentAt_.size() + queue_.size()) >= set_.perMin)
    {
        ++stats_.skipped;
        return;
    }
    queue_.push_back(r);
    cv_.notify_one();
}

std::string TelegramNotifier::caption(const RecordingInfo& r)
{
    char when[16] = "";
    std::time_t t = (std::time_t)(r.startMs / 1000);
    std::tm tmv{};
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    std::strftime(when, sizeof(when), "%H:%M:%S", &tmv);
    char buf[512];
    std::snprintf(buf, sizeof(buf), "%.4f MHz", r.freqHz / 1e6);
    std::string s = buf;
    if (!r.label.empty()) s += " · " + r.label;
    std::snprintf(buf, sizeof(buf), "\n%s · %.1f s", when, r.durationMs / 1000.0);
    s += buf;
    if (!r.rx.empty() && r.rx != "main") s += " · " + r.rx;
    s += r.voice ? "\nvoice" : r.doubtful ? "\ndoubtful" : "\nnot voice";
    std::snprintf(buf, sizeof(buf), " · score %.2f", r.score);
    s += buf;
    if (r.ruleVoice) s += " (frequency rule)";
    if (s.size() > 900) s.resize(900);
    return s;
}

// Value inside double quotes of a curl config file.
std::string TelegramNotifier::curlQuote(const std::string& s)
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

static std::string jsonString(const std::string& body, const char* key)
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

static long long jsonNumber(const std::string& body, const char* key)
{
    const std::string k = std::string("\"") + key + "\":";
    size_t p = body.find(k);
    return p == std::string::npos ? 0 : std::atoll(body.c_str() + p + k.size());
}

std::string TelegramNotifier::call(const std::string& method, const std::vector<std::pair<std::string, std::string>>& fields,
                                   const std::vector<File>& files, std::string& response, int maxTimeS)
{
    Settings s;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        s = set_;
    }
    std::error_code ec;
    fs::path dir = fs::temp_directory_path(ec) / "airbandscan-tg";
    fs::create_directories(dir, ec);
    fs::path cfgPath = dir / ("c" + std::to_string(nowMs()) + "-" + std::to_string(seq_++) + ".cfg");
    {
        std::ofstream f(cfgPath, std::ios::trunc);
        if (!f) return "cannot write a temporary curl config";
        f << "url = " << curlQuote(s.apiUrl + "/bot" + s.token + "/" + method) << "\n";
        if (!s.proxy.empty()) f << "proxy = " << curlQuote(s.proxy) << "\n";   // may contain a password: config file, never the command line
        for (auto& [k, v] : fields) f << "form-string = " << curlQuote(k + "=" + v) << "\n";
        for (auto& fl : files)
            f << "form = " << curlQuote(fl.field + "=@" + fl.path + ";type=" + fl.mime + ";filename=" + fl.name) << "\n";
    }
    fs::permissions(cfgPath, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);

    // A hung connection is common when IPv6 is announced but does not work: after a connect
    // failure the call is repeated once over IPv4 and, if that works, IPv4 is kept.
    int rc = 0;
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        const bool v4 = forceIpv4_.load();
        const std::string cmd = std::string("curl -sS --connect-timeout 15 --max-time ") + std::to_string(maxTimeS) + (v4 ? " -4" : "") +
                                " -K \"" + cfgPath.string() + "\" 2>&1";
        response.clear();
        FILE* p = POPEN(cmd.c_str(), "r");
        if (!p)
        {
            fs::remove(cfgPath, ec);
            return "cannot run curl";
        }
        char buf[2048];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof(buf), p)) > 0 && response.size() < 65536) response.append(buf, n);
        rc = PCLOSE(p);
        const bool netFail = response.find("curl: (28)") != std::string::npos || response.find("curl: (7)") != std::string::npos ||
                             response.find("curl: (35)") != std::string::npos || response.find("curl: (56)") != std::string::npos;
        if (netFail && !v4 && s.proxy.empty() && attempt == 0) { forceIpv4_ = true; continue; }
        if (!netFail && v4 && response.find("\"ok\"") != std::string::npos) break;
        if (netFail && v4 && attempt == 0 && s.proxy.empty()) { forceIpv4_ = false; }
        break;
    }
    fs::remove(cfgPath, ec);

    {
        size_t k = response.find("\"ok\"");
        if (k != std::string::npos)
        {
            k += 4;
            while (k < response.size() && (response[k] == ' ' || response[k] == ':')) ++k;
            if (response.compare(k, 4, "true") == 0) return "";
        }
    }
    std::string d = jsonString(response, "description");
    if (!d.empty()) return d;
    std::string r = response;
    if (r.size() > 200) r.resize(200);
    while (!r.empty() && (r.back() == '\n' || r.back() == '\r')) r.pop_back();
    if (r.empty()) return "curl exited with code " + std::to_string(rc);
    if (r.find("curl: (28)") != std::string::npos || r.find("curl: (7)") != std::string::npos || r.find("curl: (6)") != std::string::npos)
        r += " - api.telegram.org is not reachable from this machine (checked IPv6 and IPv4): check the network/DNS/firewall or set telegram_proxy";
    // The token is part of the URL curl may echo in an error: never show it.
    std::lock_guard<std::mutex> lk(mtx_);
    for (size_t pos; !s.token.empty() && (pos = r.find(s.token)) != std::string::npos;) r.replace(pos, s.token.size(), "<token>");
    return r;
}

void TelegramNotifier::noteError(const std::string& e)
{
    std::lock_guard<std::mutex> lk(mtx_);
    ++stats_.failed;
    stats_.lastError = e;
    logWrite("[telegram] %s", e.c_str());
}

bool TelegramNotifier::hasToken() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    return !set_.token.empty();
}

std::string TelegramNotifier::sendDocumentTo(const std::string& chat, const std::string& path, const std::string& name,
                                             const std::string& caption)
{
    if (!hasToken()) return "telegram_token is not set";
    std::string resp;
    std::vector<std::pair<std::string, std::string>> f = {{"chat_id", chat}};
    if (!caption.empty()) f.push_back({"caption", caption});
    std::string e = call("sendDocument", f, {{"document", path, "application/zip", name}}, resp, 900);
    if (!e.empty()) logWrite("[telegram] export upload: %s", e.c_str());
    return e;
}

std::string TelegramNotifier::sendTest()
{
    Settings s;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        s = set_;
    }
    if (!s.enabled) return "Telegram is off or the token / chat is empty";
    std::string resp;
    std::string e = call("sendMessage", {{"chat_id", s.chat}, {"text", "AirBandScan: test message"}}, {}, resp);
    std::lock_guard<std::mutex> lk(mtx_);
    stats_.lastError = e;
    return e;
}

// ---- spectrogram picture -------------------------------------------------

Image TelegramNotifier::spectrogram(const std::string& spgPath)
{
    std::ifstream f(spgPath, std::ios::binary);
    if (!f) return {};
    unsigned char h[36];
    if (!f.read((char*)h, 36) || std::memcmp(h, "SPG1", 4) != 0) return {};
    uint32_t cols, rows;
    float rps, bin;
    std::memcpy(&cols, h + 4, 4);
    std::memcpy(&rows, h + 8, 4);
    std::memcpy(&rps, h + 12, 4);
    std::memcpy(&bin, h + 16, 4);
    if (cols == 0 || rows == 0 || cols > 4096 || rows > 20000 || bin <= 0) return {};
    std::vector<uint8_t> cells((size_t)cols * rows);
    if (!f.read((char*)cells.data(), (std::streamsize)cells.size())) return {};

    // +-6 kHz around the carrier, like the web page.
    const int span = (int)std::min<double>(cols, std::lround(12000.0 / bin));
    const int c0 = ((int)cols - span) / 2;
    const int sx = std::max(1, std::min(6, 640 / (int)rows));
    const int outH = std::min(span, 240);
    Image img((int)rows * sx, outH, 3);

    // black -> indigo -> red -> yellow -> white
    static const int stops[5][3] = {{0, 0, 0}, {40, 20, 110}, {200, 40, 60}, {250, 200, 40}, {255, 255, 235}};
    auto color = [&](int v, uint8_t* o)
    {
        double t = v / 255.0 * 4.0;
        int i = std::min(3, (int)t);
        double u = t - i;
        for (int k = 0; k < 3; ++k) o[k] = (uint8_t)std::lround(stops[i][k] * (1 - u) + stops[i + 1][k] * u);
    };
    for (int y = 0; y < outH; ++y)
    {
        // top = high frequency; average the bins that fall on this pixel row
        int k0 = (int)((long long)(outH - 1 - y) * span / outH), k1 = std::max(k0 + 1, (int)((long long)(outH - y) * span / outH));
        for (uint32_t r = 0; r < rows; ++r)
        {
            int sum = 0;
            for (int k = k0; k < k1; ++k) sum += cells[(size_t)r * cols + c0 + k];
            uint8_t px[3];
            color(sum / (k1 - k0), px);
            for (int d = 0; d < sx; ++d) std::memcpy(img.row(y) + ((size_t)r * sx + d) * 3, px, 3);
        }
    }
    return img;
}

// ---- worker ----------------------------------------------------------------

void TelegramNotifier::worker()
{
    uint64_t lastAnnounce = 0;
    while (!stop_)
    {
        RecordingInfo r;
        bool have = false;
        {
            std::unique_lock<std::mutex> lk(mtx_);
            cv_.wait_for(lk, std::chrono::seconds(5), [&] { return stop_ || !queue_.empty(); });
            if (stop_) return;
            if (!queue_.empty())
            {
                r = queue_.front();
                queue_.pop_front();
                have = true;
            }
        }
        if (have) process(r);

        // Tell the chat how many calls the rate limit swallowed (once the queue is idle).
        std::string text;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            if (set_.enabled && queue_.empty() && stats_.skipped > skippedAnnounced_ && stats_.skipped > lastAnnounce)
            {
                text = std::to_string(stats_.skipped - skippedAnnounced_) + " call(s) not sent (limit " + std::to_string(set_.perMin) + " per minute)";
                skippedAnnounced_ = stats_.skipped;
                lastAnnounce = stats_.skipped;
            }
        }
        if (!text.empty())
        {
            std::string resp, chat;
            {
                std::lock_guard<std::mutex> lk(mtx_);
                chat = set_.chat;
            }
            std::string e = call("sendMessage", {{"chat_id", chat}, {"text", text}}, {}, resp);
            if (!e.empty()) noteError(e);
        }
    }
}

void TelegramNotifier::process(const RecordingInfo& r)
{
    Settings s;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        s = set_;
        if (!s.enabled) return;
        sentAt_.push_back(nowMs());
    }
    const std::string cap = caption(r);
    std::string resp, err;
    long long replyTo = 0;

    std::error_code ec;
    fs::path png;
    if (s.image)
    {
        Image img = spectrogram(store_.path(r.id, ".spg"));
        if (!img.empty())
        {
            png = fs::temp_directory_path(ec) / ("airbandscan-tg-" + std::to_string(nowMs()) + "-" + std::to_string(seq_++) + ".png");
            if (writePng(png.string(), img))
            {
                err = call("sendPhoto", {{"chat_id", s.chat}, {"caption", cap}}, {{"photo", png.string(), "image/png", "signal.png"}}, resp);
                if (err.empty()) replyTo = jsonNumber(resp, "message_id");
            }
            fs::remove(png, ec);
            if (!err.empty()) { noteError(err); return; }
        }
    }

    // Audio: MP3 when it can be made, otherwise the WAV as a document.
    std::string e2;
    std::vector<std::pair<std::string, std::string>> f = {{"chat_id", s.chat}};
    if (replyTo) f.push_back({"reply_parameters", "{\"message_id\":" + std::to_string(replyTo) + "}"});
    else f.push_back({"caption", cap});
    std::string mp3Err;
    std::string method = "sendAudio";
    File file;
    if (store_.ensureMp3(r.id, s.mp3Kbps, mp3Err))
        file = {"audio", store_.path(r.id, ".mp3"), "audio/mpeg", r.id + ".mp3"};
    else
    {
        method = "sendDocument";
        file = {"document", store_.path(r.id, ".wav"), "audio/wav", r.id + ".wav"};
    }
    err = call(method, f, {file}, resp);
    if (!err.empty()) { noteError(err); return; }
    std::lock_guard<std::mutex> lk(mtx_);
    ++stats_.sent;
    stats_.lastError.clear();
}
