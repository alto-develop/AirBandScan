#include "adsb/adsb.h"

#include "util/log.h"

#include <arpa/inet.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>

namespace
{
int64_t nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

// ---- a small JSON reader (enough for aircraft.json) ----
struct J
{
    enum K { Null, Num, Str, Bool, Arr, Obj } k = Null;
    double n = 0;
    std::string s;
    std::vector<J> a;
    std::vector<std::pair<std::string, J>> o;
    const J* get(const char* key) const
    {
        for (auto& kv : o)
            if (kv.first == key) return &kv.second;
        return nullptr;
    }
};

struct Parser
{
    const std::string& t;
    size_t i = 0;
    int depth = 0;
    explicit Parser(const std::string& s) : t(s) {}
    void ws() { while (i < t.size() && (t[i] == ' ' || t[i] == '\n' || t[i] == '\r' || t[i] == '\t')) ++i; }
    bool str(std::string& out)
    {
        if (i >= t.size() || t[i] != '"') return false;
        ++i;
        out.clear();
        while (i < t.size() && t[i] != '"')
        {
            if (t[i] == '\\' && i + 1 < t.size())
            {
                ++i;
                switch (t[i])
                {
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'u': i = std::min(t.size() - 1, i + 4); out += '?'; break;
                default: out += t[i];
                }
            }
            else out += t[i];
            ++i;
        }
        if (i >= t.size()) return false;
        ++i;
        return true;
    }
    bool value(J& v)
    {
        ws();
        if (i >= t.size() || ++depth > 20) return false;
        struct D { int& d; ~D() { --d; } } guard{depth};
        char c = t[i];
        if (c == '{')
        {
            v.k = J::Obj;
            ++i;
            ws();
            if (i < t.size() && t[i] == '}') { ++i; return true; }
            while (true)
            {
                ws();
                std::string key;
                if (!str(key)) return false;
                ws();
                if (i >= t.size() || t[i] != ':') return false;
                ++i;
                J child;
                if (!value(child)) return false;
                v.o.emplace_back(std::move(key), std::move(child));
                ws();
                if (i < t.size() && t[i] == ',') { ++i; continue; }
                if (i < t.size() && t[i] == '}') { ++i; return true; }
                return false;
            }
        }
        if (c == '[')
        {
            v.k = J::Arr;
            ++i;
            ws();
            if (i < t.size() && t[i] == ']') { ++i; return true; }
            while (true)
            {
                J child;
                if (!value(child)) return false;
                v.a.push_back(std::move(child));
                ws();
                if (i < t.size() && t[i] == ',') { ++i; continue; }
                if (i < t.size() && t[i] == ']') { ++i; return true; }
                return false;
            }
        }
        if (c == '"') { v.k = J::Str; return str(v.s); }
        if (t.compare(i, 4, "true") == 0) { v.k = J::Bool; v.n = 1; i += 4; return true; }
        if (t.compare(i, 5, "false") == 0) { v.k = J::Bool; v.n = 0; i += 5; return true; }
        if (t.compare(i, 4, "null") == 0) { i += 4; return true; }
        char* e = nullptr;
        v.n = std::strtod(t.c_str() + i, &e);
        if (e == t.c_str() + i) return false;
        v.k = J::Num;
        i = (size_t)(e - t.c_str());
        return true;
    }
};

double num(const J& o, const char* key, double def)
{
    const J* v = o.get(key);
    return v && v->k == J::Num ? v->n : def;
}
std::string trim(std::string s)
{
    while (!s.empty() && (s.back() == ' ' || s.back() == '\0')) s.pop_back();
    size_t a = s.find_first_not_of(' ');
    return a == std::string::npos ? "" : s.substr(a);
}

std::string dechunk(const std::string& b)
{
    std::string out;
    size_t i = 0;
    while (i < b.size())
    {
        size_t e = b.find("\r\n", i);
        if (e == std::string::npos) break;
        size_t n = std::strtoul(b.substr(i, e - i).c_str(), nullptr, 16);
        if (n == 0) break;
        out += b.substr(e + 2, n);
        i = e + 2 + n + 2;
    }
    return out;
}
} // namespace

bool AdsbMonitor::parseAircraftJson(const std::string& text, std::vector<Aircraft>& out, long& messages, std::string& err)
{
    Parser p(text);
    J root;
    if (!p.value(root) || root.k != J::Obj) { err = "not a JSON object"; return false; }
    const J* list = root.get("aircraft");
    if (!list || list->k != J::Arr) { err = "no \"aircraft\" array (is this aircraft.json?)"; return false; }
    std::vector<Aircraft> v;
    for (auto& e : list->a)
    {
        if (e.k != J::Obj) continue;
        Aircraft a;
        const J* h = e.get("hex");
        if (!h || h->k != J::Str) continue;
        a.hex = h->s;
        if (const J* f = e.get("flight"); f && f->k == J::Str) a.flight = trim(f->s);
        if (const J* f = e.get("squawk"); f && f->k == J::Str) a.squawk = f->s;
        if (const J* f = e.get("category"); f && f->k == J::Str) a.category = f->s;
        if (const J* f = e.get("alt_baro"))
        {
            if (f->k == J::Num) a.altFt = (int)std::lround(f->n);
            else if (f->k == J::Str && f->s == "ground") { a.altFt = 0; a.ground = true; }
        }
        else if (const J* g = e.get("altitude"); g && g->k == J::Num) a.altFt = (int)std::lround(g->n);   // old dump1090
        a.gs = num(e, "gs", num(e, "speed", -1));
        a.track = num(e, "track", -1);
        a.rssi = num(e, "rssi", 0);
        a.seen = num(e, "seen", 0);
        a.messages = (long)num(e, "messages", 0);
        const J* la = e.get("lat");
        const J* lo = e.get("lon");
        if (la && lo && la->k == J::Num && lo->k == J::Num && std::fabs(la->n) <= 90 && std::fabs(lo->n) <= 180)
        {
            a.hasPos = true;
            a.lat = la->n;
            a.lon = lo->n;
        }
        v.push_back(a);
    }
    messages = (long)num(root, "messages", -1);
    out = std::move(v);
    return true;
}

void AdsbMonitor::distanceBearing(double lat0, double lon0, double lat1, double lon1, double& km, double& bearingDeg)
{
    const double R = 6371.0088, d2r = M_PI / 180.0;
    const double p0 = lat0 * d2r, p1 = lat1 * d2r, dl = (lon1 - lon0) * d2r;
    const double a = std::sin((p1 - p0) / 2) * std::sin((p1 - p0) / 2) + std::cos(p0) * std::cos(p1) * std::sin(dl / 2) * std::sin(dl / 2);
    km = 2 * R * std::asin(std::min(1.0, std::sqrt(a)));
    const double y = std::sin(dl) * std::cos(p1);
    const double x = std::cos(p0) * std::sin(p1) - std::sin(p0) * std::cos(p1) * std::cos(dl);
    bearingDeg = std::fmod(std::atan2(y, x) / d2r + 360.0, 360.0);
}

bool AdsbMonitor::fetch(const std::string& src, std::string& body, std::string& err)
{
    body.clear();
    if (src.rfind("http://", 0) != 0)
    {
        std::error_code ec;
        auto t = std::filesystem::last_write_time(src, ec);
        if (ec) { err = "cannot open " + src; return false; }
        auto age = std::chrono::duration_cast<std::chrono::seconds>(std::filesystem::file_time_type::clock::now() - t).count();
        std::ifstream f(src, std::ios::binary);
        if (!f) { err = "cannot read " + src; return false; }
        body.assign(std::istreambuf_iterator<char>(f), {});
        if (age > 15) { err = "the decoder has not updated " + src + " for " + std::to_string(age) + " s (is it running?)"; return false; }
        return true;
    }
    std::string rest = src.substr(7), hostport = rest.substr(0, rest.find('/')), path = rest.find('/') == std::string::npos ? "/" : rest.substr(rest.find('/'));
    std::string host = hostport, port = "80";
    if (size_t c = hostport.rfind(':'); c != std::string::npos) { host = hostport.substr(0, c); port = hostport.substr(c + 1); }
    addrinfo hints{}, *res = nullptr;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0 || !res) { err = "cannot resolve " + host; return false; }
    int fd = -1;
    for (addrinfo* ai = res; ai; ai = ai->ai_next)
    {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) continue;
        timeval tv{3, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) { err = "cannot connect to " + hostport + " (is the decoder running?)"; return false; }
    std::string req = "GET " + path + " HTTP/1.0\r\nHost: " + host + "\r\nUser-Agent: AirBandScan\r\nConnection: close\r\n\r\n";
    if (send(fd, req.data(), req.size(), MSG_NOSIGNAL) != (ssize_t)req.size()) { close(fd); err = "send failed"; return false; }
    std::string resp;
    char buf[16384];
    ssize_t n;
    while ((n = recv(fd, buf, sizeof buf, 0)) > 0 && resp.size() < 16u * 1024 * 1024) resp.append(buf, (size_t)n);
    close(fd);
    size_t he = resp.find("\r\n\r\n");
    if (he == std::string::npos || resp.compare(0, 5, "HTTP/") != 0) { err = "no HTTP answer from " + hostport; return false; }
    std::string head = resp.substr(0, he);
    if (head.find(" 200") == std::string::npos) { err = "HTTP error from the decoder: " + head.substr(0, head.find("\r\n")); return false; }
    body = resp.substr(he + 4);
    std::string lower = head;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    if (lower.find("transfer-encoding: chunked") != std::string::npos) body = dechunk(body);
    return true;
}

AdsbMonitor::AdsbMonitor()
{
    th_ = std::thread([this] { worker(); });
}

AdsbMonitor::~AdsbMonitor()
{
    stop_ = true;
    cv_.notify_all();
    if (th_.joinable()) th_.join();
}

void AdsbMonitor::configure(const Config& c)
{
    std::lock_guard<std::mutex> lk(mtx_);
    const bool changed = enabled_ != c.adsbEnabled || source_ != c.adsbSource;
    enabled_ = c.adsbEnabled;
    source_ = c.adsbSource;
    hasStation_ = std::fabs(c.adsbLat) <= 90 && std::fabs(c.adsbLon) <= 180 && !(c.adsbLat == 0 && c.adsbLon == 0);
    lat_ = c.adsbLat;
    lon_ = c.adsbLon;
    intervalS_ = std::clamp(c.adsbIntervalS, 1, 60);
    if (changed)
    {
        snap_ = AdsbSnapshot{};
        lastMsgs_ = -1;
    }
    cv_.notify_all();
}

AdsbSnapshot AdsbMonitor::snapshot() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    return snap_;
}
bool AdsbMonitor::enabled() const { std::lock_guard<std::mutex> lk(mtx_); return enabled_; }
bool AdsbMonitor::hasStation() const { std::lock_guard<std::mutex> lk(mtx_); return hasStation_; }
double AdsbMonitor::stationLat() const { std::lock_guard<std::mutex> lk(mtx_); return lat_; }
double AdsbMonitor::stationLon() const { std::lock_guard<std::mutex> lk(mtx_); return lon_; }

void AdsbMonitor::pollOnce()
{
    std::string src;
    bool st;
    double la, lo;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        src = source_;
        st = hasStation_;
        la = lat_;
        lo = lon_;
    }
    std::string body, err;
    std::vector<Aircraft> ac;
    long msgs = -1;
    bool ok = fetch(src, body, err) && parseAircraftJson(body, ac, msgs, err);
    const int64_t now = nowMs();
    std::lock_guard<std::mutex> lk(mtx_);
    if (src != source_) return;   // reconfigured while fetching
    if (!ok)
    {
        if (snap_.ok || snap_.error != err) logWrite("[adsb] %s", err.c_str());
        snap_.ok = false;
        snap_.error = err;
        snap_.aircraft.clear();
        snap_.withPos = 0;
        return;
    }
    std::time_t t = (std::time_t)(now / 1000);
    std::tm tm{};
    localtime_r(&t, &tm);
    if (tm.tm_yday != dayOfYear_)
    {
        std::fill(std::begin(snap_.maxRangeKm), std::end(snap_.maxRangeKm), 0.0);
        snap_.maxRangeTodayKm = 0;
        dayOfYear_ = tm.tm_yday;
    }
    ac.erase(std::remove_if(ac.begin(), ac.end(), [](const Aircraft& a) { return a.seen > 60; }), ac.end());
    int withPos = 0;
    for (auto& a : ac)
        if (a.hasPos)
        {
            ++withPos;
            if (st)
            {
                distanceBearing(la, lo, a.lat, a.lon, a.distKm, a.bearing);
                if (a.distKm < 700)   // a decoder glitch must not stretch the range plot
                {
                    int sec = std::clamp((int)(a.bearing / 10.0), 0, 35);
                    snap_.maxRangeKm[sec] = std::max(snap_.maxRangeKm[sec], a.distKm);
                    snap_.maxRangeTodayKm = std::max(snap_.maxRangeTodayKm, a.distKm);
                }
            }
        }
    std::sort(ac.begin(), ac.end(), [](const Aircraft& x, const Aircraft& y) {
        const bool xd = x.distKm >= 0, yd = y.distKm >= 0;
        if (xd != yd) return xd;
        if (xd) return x.distKm < y.distKm;
        return x.hex < y.hex;
    });
    snap_.ok = true;
    snap_.error.clear();
    snap_.updatedMs = now;
    snap_.aircraft = std::move(ac);
    snap_.withPos = withPos;
    if (msgs >= 0)
    {
        if (lastMsgs_ >= 0 && now > lastMsgsMs_ && msgs >= lastMsgs_)
            snap_.messagesPerSec = (double)(msgs - lastMsgs_) * 1000.0 / (double)(now - lastMsgsMs_);
        lastMsgs_ = msgs;
        lastMsgsMs_ = now;
        snap_.messagesTotal = msgs;
    }
    if (now - lastHistMs_ >= 60000)
    {
        lastHistMs_ = now;
        snap_.history.emplace_back(now, (int)snap_.aircraft.size());
        if (snap_.history.size() > 1440) snap_.history.erase(snap_.history.begin());
    }
}

void AdsbMonitor::worker()
{
    while (!stop_)
    {
        int wait;
        bool en;
        {
            std::unique_lock<std::mutex> lk(mtx_);
            en = enabled_;
            wait = en ? intervalS_ : 2;
        }
        if (en) pollOnce();
        std::unique_lock<std::mutex> lk(mtx_);
        cv_.wait_for(lk, std::chrono::seconds(wait), [&] { return stop_.load(); });
    }
}
