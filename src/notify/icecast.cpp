#include "notify/icecast.h"

#include "audio/audio_files.h"
#include "util/log.h"
#include "version.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
#define CLOSESOCK closesocket
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t;
#define INVALID_SOCKET (-1)
#define CLOSESOCK close
#endif

namespace
{
constexpr int kRate = 8000;
constexpr int kOutRate = 16000;
constexpr int kTick = 160; // 20 ms
constexpr size_t kMaxBacklog = 12000; // 1.5 s per source: older audio is dropped to stay close to real time

std::vector<std::string> splitNames(const std::string& s)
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

bool sendAll(sock_t s, const char* p, size_t n)
{
    while (n)
    {
#ifdef _WIN32
        int w = ::send(s, p, (int)n, 0);
#elif defined(MSG_NOSIGNAL)
        ssize_t w = ::send(s, p, n, MSG_NOSIGNAL);
#else
        ssize_t w = ::send(s, p, n, 0);
#endif
        if (w <= 0) return false;
        p += w;
        n -= (size_t)w;
    }
    return true;
}

// TCP connect with a timeout.
sock_t connectTo(const std::string& host, int port, int timeoutMs, std::string& err)
{
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0 || !res)
    {
        err = "cannot resolve " + host;
        return INVALID_SOCKET;
    }
    sock_t s = INVALID_SOCKET;
    for (addrinfo* a = res; a; a = a->ai_next)
    {
        s = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (s == INVALID_SOCKET) continue;
#ifdef _WIN32
        u_long nb = 1;
        ioctlsocket(s, FIONBIO, &nb);
#else
        fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
#endif
        int rc = ::connect(s, a->ai_addr, (int)a->ai_addrlen);
        bool ok = rc == 0;
        if (!ok)
        {
            fd_set wf;
            FD_ZERO(&wf);
            FD_SET(s, &wf);
            timeval tv{timeoutMs / 1000, (timeoutMs % 1000) * 1000};
            if (select((int)s + 1, nullptr, &wf, nullptr, &tv) > 0)
            {
                int soerr = 0;
                socklen_t len = sizeof(soerr);
                getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&soerr, &len);
                ok = soerr == 0;
            }
        }
        if (ok)
        {
#ifdef _WIN32
            u_long b = 0;
            ioctlsocket(s, FIONBIO, &b);
            DWORD t = 5000;
            setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&t, sizeof(t));
            setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&t, sizeof(t));
#else
            fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) & ~O_NONBLOCK);
            timeval t{5, 0};
            setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof(t));
            setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof(t));
#endif
            int one = 1;
            setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof(one));
            freeaddrinfo(res);
            return s;
        }
        CLOSESOCK(s);
        s = INVALID_SOCKET;
    }
    freeaddrinfo(res);
    err = "cannot connect to " + host + ":" + std::to_string(port);
    return INVALID_SOCKET;
}
} // namespace

// ---------------------------------------------------------------------------

IcecastStreamer::Settings IcecastStreamer::Settings::from(const Config& c)
{
    Settings s;
    s.enabled = c.icecastEnabled && !c.icecastHost.empty() && !c.icecastPassword.empty();
    s.host = c.icecastHost;
    s.port = c.icecastPort;
    s.mount = c.icecastMount;
    s.user = c.icecastUser.empty() ? "source" : c.icecastUser;
    s.password = c.icecastPassword;
    s.name = c.icecastName;
    s.bitrate = c.icecastBitrate;
    s.mode = c.icecastMode;
    s.lists = splitNames(c.icecastLists);
    return s;
}

std::string IcecastStreamer::base64(const std::string& in)
{
    static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o;
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3)
    {
        unsigned v = ((unsigned char)in[i] << 16) | ((unsigned char)in[i + 1] << 8) | (unsigned char)in[i + 2];
        o += t[v >> 18];
        o += t[(v >> 12) & 63];
        o += t[(v >> 6) & 63];
        o += t[v & 63];
    }
    if (i + 1 == in.size())
    {
        unsigned v = (unsigned char)in[i] << 16;
        o += t[v >> 18];
        o += t[(v >> 12) & 63];
        o += "==";
    }
    else if (i + 2 == in.size())
    {
        unsigned v = ((unsigned char)in[i] << 16) | ((unsigned char)in[i + 1] << 8);
        o += t[v >> 18];
        o += t[(v >> 12) & 63];
        o += t[(v >> 6) & 63];
        o += '=';
    }
    return o;
}

std::string IcecastStreamer::mountFor(const Settings& s, const std::string& rx)
{
    if (s.mode == "per_receiver") return s.mount + "-" + rx;
    return s.mount;
}

std::string IcecastStreamer::request(const Settings& s, const std::string& mount, bool useSource, const std::string& version)
{
    // Header values must not contain line breaks.
    auto clean = [](std::string v) { for (auto& ch : v) if (ch == '\r' || ch == '\n') ch = ' '; return v; };
    std::string r = useSource ? "SOURCE " + mount + " HTTP/1.0\r\n" : "PUT " + mount + " HTTP/1.1\r\n";
    r += "Host: " + s.host + ":" + std::to_string(s.port) + "\r\n";
    r += "Authorization: Basic " + base64(s.user + ":" + s.password) + "\r\n";
    r += "User-Agent: AirBandScan/" + version + "\r\n";
    r += "Content-Type: audio/mpeg\r\n";
    r += "Ice-Name: " + clean(s.name) + "\r\n";
    r += "Ice-Public: 0\r\n";
    r += "Ice-Audio-Info: ice-samplerate=" + std::to_string(kOutRate) + ";ice-bitrate=" + std::to_string(s.bitrate) + ";ice-channels=1\r\n";
    r += "\r\n";
    return r;
}

// ---------------------------------------------------------------------------

class IcecastStreamer::Stream
{
public:
    Stream(IcecastStreamer& owner, Settings s, std::string mount) : owner_(owner), set_(std::move(s)), mount_(std::move(mount))
    {
        th_ = std::thread([this] { run(); });
    }
    ~Stream()
    {
        stop_ = true;
        if (th_.joinable()) th_.join();
    }

    void push(const std::string& key, const float* a, size_t n)
    {
        if (!connected_) return; // nobody listens to the mount: do not pile up audio
        std::lock_guard<std::mutex> lk(mtx_);
        Src& s = src_[key];
        s.fifo.insert(s.fifo.end(), a, a + n);
        if (s.fifo.size() > kMaxBacklog) s.fifo.erase(s.fifo.begin(), s.fifo.begin() + (long)(s.fifo.size() - kMaxBacklog));
        s.ended = false;
        s.lastPush = std::chrono::steady_clock::now();
    }
    void end(const std::string& key)
    {
        std::lock_guard<std::mutex> lk(mtx_);
        auto it = src_.find(key);
        if (it != src_.end()) it->second.ended = true;
    }
    bool connected() const { return connected_; }
    std::atomic<uint64_t> bytes{0}, reconnects{0};

private:
    struct Src
    {
        std::deque<float> fifo;
        bool ended = false;
        std::chrono::steady_clock::time_point lastPush;
    };

    bool open(std::string& err)
    {
        for (int attempt = 0; attempt < 2; ++attempt)
        {
            const bool useSource = attempt == 1 ? true : useSource_;
            if (attempt == 1 && useSource_) break;
            sock_t s = connectTo(set_.host, set_.port, 4000, err);
            if (s == INVALID_SOCKET) return false;
            std::string req = request(set_, mount_, useSource, AIRBANDSCAN_VERSION);
            char line[256] = {};
            bool ok = sendAll(s, req.data(), req.size());
            int got = ok ? (int)::recv(s, line, sizeof(line) - 1, 0) : -1;
            std::string st(line, got > 0 ? (size_t)got : 0);
            if (got > 0 && st.find(" 200") != std::string::npos && st.compare(0, 4, "HTTP") == 0)
            {
                sock_ = s;
                useSource_ = useSource;
                return true;
            }
            err = got > 0 ? "server said: " + st.substr(0, st.find('\r')) : "no answer from the server";
            CLOSESOCK(s);
            if (st.find("401") != std::string::npos) { err = "server refused the user or password (401)"; return false; }
        }
        return false;
    }

    void run()
    {
        using clock = std::chrono::steady_clock;
        Mp3Stream enc;
        std::vector<uint8_t> out;
        std::vector<int16_t> pcm(kTick);
        auto next = clock::now();
        while (!stop_)
        {
            if (!connected_)
            {
                std::string err;
                if (!enc.isOpen() && !enc.open(kRate, kOutRate, set_.bitrate, err)) {}
                if (enc.isOpen() && open(err))
                {
                    connected_ = true;
                    std::lock_guard<std::mutex> lk(owner_.mtx_);
                    owner_.lastError_.clear();
                    logWrite("[icecast] streaming to %s:%d%s", set_.host.c_str(), set_.port, mount_.c_str());
                }
                else
                {
                    {
                        std::lock_guard<std::mutex> lk(owner_.mtx_);
                        owner_.lastError_ = mount_ + ": " + err;
                    }
                    for (int i = 0; i < 50 && !stop_; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    continue;
                }
                next = clock::now();
            }
            next += std::chrono::milliseconds(20);
            std::this_thread::sleep_until(next);

            // mix one 20 ms tick
            float mix[kTick] = {};
            {
                std::lock_guard<std::mutex> lk(mtx_);
                const auto now = clock::now();
                for (auto it = src_.begin(); it != src_.end();)
                {
                    Src& s = it->second;
                    const size_t take = std::min<size_t>(kTick, s.fifo.size());
                    for (size_t i = 0; i < take; ++i) mix[i] += s.fifo[i];
                    s.fifo.erase(s.fifo.begin(), s.fifo.begin() + (long)take);
                    if (s.fifo.empty() && (s.ended || now - s.lastPush > std::chrono::seconds(3))) it = src_.erase(it);
                    else ++it;
                }
            }
            for (int i = 0; i < kTick; ++i)
            {
                float v = mix[i];
                if (v > 1.f || v < -1.f) v = std::tanh(v); // several calls at once
                pcm[i] = (int16_t)std::lround(std::clamp(v, -1.f, 1.f) * 30000.f);
            }
            out.clear();
            bool ok = enc.encode(pcm.data(), kTick, out);
            if (ok && !out.empty())
            {
                ok = sendAll(sock_, (const char*)out.data(), out.size());
                bytes += out.size();
            }
            if (!ok)
            {
                CLOSESOCK(sock_);
                connected_ = false;
                ++reconnects;
                std::lock_guard<std::mutex> lk(mtx_);
                src_.clear();
                logWrite("[icecast] connection to %s:%d%s lost, retrying", set_.host.c_str(), set_.port, mount_.c_str());
                enc.close(); // a new MP3 stream starts clean
            }
        }
        if (connected_) CLOSESOCK(sock_);
        connected_ = false;
    }

    IcecastStreamer& owner_;
    const Settings set_;
    const std::string mount_;
    std::mutex mtx_;
    std::map<std::string, Src> src_;
    std::atomic<bool> stop_{false}, connected_{false};
    bool useSource_ = false;
    sock_t sock_ = INVALID_SOCKET;
    std::thread th_;
};

// ---------------------------------------------------------------------------

IcecastStreamer::IcecastStreamer(const FreqRegistry& reg) : reg_(reg) {}

IcecastStreamer::~IcecastStreamer()
{
    stopAll();
}

void IcecastStreamer::stopAll()
{
    std::map<std::string, std::unique_ptr<Stream>> dying;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        dying.swap(streams_);
    }
    dying.clear(); // joins the stream threads outside the lock
}

void IcecastStreamer::configure(const Config& c)
{
    Settings s = Settings::from(c);
    bool same;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        same = set_.enabled == s.enabled && set_.host == s.host && set_.port == s.port && set_.mount == s.mount &&
               set_.user == s.user && set_.password == s.password && set_.name == s.name && set_.bitrate == s.bitrate &&
               set_.mode == s.mode;
        set_ = s;
    }
    if (!same) stopAll();
    // Keep every mount alive (with silence) even before the first call arrives.
    std::lock_guard<std::mutex> lk(mtx_);
    if (!set_.enabled) return;
    std::vector<std::string> rxs = set_.mode == "per_receiver" ? c.receiverNames() : std::vector<std::string>{"main"};
    for (auto& rx : rxs)
    {
        const std::string mount = mountFor(set_, rx);
        auto& slot = streams_[mount];
        if (!slot) slot = std::make_unique<Stream>(*this, set_, mount);
    }
}

void IcecastStreamer::push(const std::string& rx, int channelId, double freqHz, const float* audio, size_t n)
{
    Stream* st = nullptr;
    const std::string key = rx + "#" + std::to_string(channelId);
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (!set_.enabled) return;
        if (!set_.lists.empty() && !reg_.inLists(freqHz, set_.lists)) return;
        const std::string mount = mountFor(set_, rx);
        auto& slot = streams_[mount];
        if (!slot) slot = std::make_unique<Stream>(*this, set_, mount);
        st = slot.get();
        st->push(key, audio, n); // short, non-blocking
    }
}

void IcecastStreamer::end(const std::string& rx, int channelId)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (!set_.enabled) return;
    const std::string key = rx + "#" + std::to_string(channelId);
    auto it = streams_.find(mountFor(set_, rx));
    if (it != streams_.end()) it->second->end(key);
}

IcecastStreamer::Stats IcecastStreamer::stats() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    Stats s;
    s.enabled = set_.enabled;
    s.streams = (int)streams_.size();
    for (auto& [m, st] : streams_)
    {
        s.connected += st->connected() ? 1 : 0;
        s.bytes += st->bytes;
        s.reconnects += st->reconnects;
    }
    s.lastError = lastError_;
    return s;
}
