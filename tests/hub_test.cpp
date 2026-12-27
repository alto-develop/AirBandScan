// RF Analytics Hub push: JSON, registration, telemetry on change, token, a dead or failing Hub (fake server).
#include "notify/hub.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>

#include "engine/config.h"

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

struct Req { std::string line, auth, body; };
static std::mutex mtx;
static std::vector<Req> reqs;
static std::atomic<int> status{200};
static std::atomic<bool> quit{false};

static void serve(int ls)
{
    while (!quit)
    {
        int c = accept(ls, nullptr, nullptr);
        if (c < 0) break;
        std::string in;
        char buf[4096];
        size_t need = 0, hdr = std::string::npos;
        while (true)
        {
            ssize_t n = recv(c, buf, sizeof buf, 0);
            if (n <= 0) break;
            in.append(buf, n);
            if (hdr == std::string::npos && (hdr = in.find("\r\n\r\n")) != std::string::npos)
            {
                size_t cl = in.find("Content-Length:");
                if (cl == std::string::npos) cl = in.find("content-length:");
                need = cl == std::string::npos ? 0 : (size_t)std::atoi(in.c_str() + cl + 15);
                hdr += 4;
            }
            if (hdr != std::string::npos && in.size() >= hdr + need) break;
        }
        Req r;
        r.line = in.substr(0, in.find("\r\n"));
        size_t a = in.find("Authorization:");
        if (a == std::string::npos) a = in.find("authorization:");
        if (a != std::string::npos) r.auth = in.substr(a + 14, in.find("\r\n", a) - a - 14);
        if (hdr != std::string::npos) r.body = in.substr(hdr);
        {
            std::lock_guard<std::mutex> lk(mtx);
            reqs.push_back(r);
        }
        const std::string body = r.line.find("/status") != std::string::npos ? "{\"version\":\"0.1.3\",\"auth_enabled\":true}" : "{\"ok\":true}";
        std::string out = "HTTP/1.1 " + std::to_string(status.load()) + " X\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
        send(c, out.data(), out.size(), 0);
        close(c);
    }
}

static bool waitFor(int ms, const std::function<bool()>& f)
{
    for (int i = 0; i < ms / 50; ++i)
    {
        if (f()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return f();
}

static int count(const char* part)
{
    std::lock_guard<std::mutex> lk(mtx);
    int n = 0;
    for (auto& r : reqs) n += r.line.find(part) != std::string::npos;
    return n;
}

int main()
{
    HubSensor s;
    s.sensorId = "abs_node01_hf_rsp1";
    s.receiver = "rx5_hf";
    s.device = "sdrplay";
    s.hardwareProfile = "sdrplay";
    s.band = "HF";
    s.loMhz = 5.485;
    s.hiMhz = 14.2;
    s.calibration = "g38.6_ppm56_conv125.000_loop_nofilter";
    s.site = "site01";
    s.independenceGroup = "site01";
    s.antenna = "loop \"5-30\"";
    s.state = "normal";
    s.validity = "valid";
    s.score = 1;
    s.jam = 0.6;
    s.jamMax = 0.9;
    s.running = true;
    s.reasons = {"overloads"};

    const std::string tj = HubReporter::telemetryJson(s, "2026-12-22T11:00:00Z", 20);
    CHECK(tj.find("\"band\":\"HF\"") != std::string::npos && tj.find("\"frequency_mhz\":9.8425") != std::string::npos);
    CHECK(tj.find("\"bandwidth_khz\":8715.0") != std::string::npos && tj.find("\"data_validity\":\"valid\"") != std::string::npos);
    CHECK(tj.find("\"noise_floor_delta_db\":0.6") != std::string::npos && tj.find("\"adc_clipping_pct\":null") != std::string::npos);
    CHECK(tj.find("\"zones\"") == std::string::npos);   // no zones: the field is left out
    s.zonesJson = "[{\"freq_mhz\":120.2000,\"radius_khz\":0,\"kind\":\"frequency\",\"state\":\"CLEARED\",\"state_changed_at\":\"2026-12-22T11:00:00Z\",\"level\":1,\"left_s\":0}]";
    const std::string tz = HubReporter::telemetryJson(s, "2026-12-22T11:00:00Z", 20);
    CHECK(tz.find("\"zones\":[{\"freq_mhz\":120.2000") != std::string::npos && tz.find("\"state\":\"CLEARED\"") != std::string::npos);
    CHECK(tz.find("\"reasons\":[\"overloads\"],\"zones\"") != std::string::npos);
    const std::string rj = HubReporter::registerJson(s);
    CHECK(rj.find("\"independence_group\":\"site01\"") != std::string::npos && rj.find("\"antenna_id\":\"loop__5-30_\"") != std::string::npos);
    CHECK(rj.find("loop \\\"5-30\\\"") != std::string::npos);   // quotes escaped
    CHECK(HubReporter::isoTime(1700000000000LL) == "2023-11-14T22:13:20Z");

    int ls = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    bind(ls, (sockaddr*)&a, sizeof a);
    listen(ls, 8);
    socklen_t al = sizeof a;
    getsockname(ls, (sockaddr*)&a, &al);
    std::thread srv(serve, ls);

    std::mutex sm;
    HubSensor cur = s;
    HubReporter hub;
    hub.setProvider([&] { std::lock_guard<std::mutex> lk(sm); return std::vector<HubSensor>{cur}; });
    Config c;
    c.hubEnabled = true;
    c.hubUrl = "http://127.0.0.1:" + std::to_string(ntohs(a.sin_port)) + "/";
    c.hubToken = "s3cret-token";
    c.hubIntervalS = 5;
    hub.configure(c);

    std::string info;
    CHECK(hub.test(info).empty() && info.find("0.1.3") != std::string::npos && info.find("authorization on") != std::string::npos);
    CHECK(waitFor(6000, [] { return count("/api/v1/telemetry") >= 1; }));
    CHECK(count("/api/v1/sensors/register") == 1);
    {
        std::lock_guard<std::mutex> lk(mtx);
        bool tel = false, reg = false;
        for (auto& r : reqs)
        {
            CHECK(r.auth.find("Bearer s3cret-token") != std::string::npos);
            if (r.line.find("POST /api/v1/telemetry") == 0) tel = r.body.find("\"sensor_id\":\"abs_node01_hf_rsp1\"") != std::string::npos;
            if (r.line.find("POST /api/v1/sensors/register") == 0) reg = r.body.find("\"sensor_type\":\"sdr\"") != std::string::npos;
        }
        CHECK(tel && reg);
    }
    // a state change goes out at once (not after the 5 s interval)
    const int before = count("/api/v1/telemetry");
    {
        std::lock_guard<std::mutex> lk(sm);
        cur.state = "suspected";
        cur.reasons = {"overloads", "noise_shelf"};
    }
    CHECK(waitFor(3500, [&] { return count("/api/v1/telemetry") > before; }));
    // a new calibration profile registers again
    {
        std::lock_guard<std::mutex> lk(sm);
        cur.calibration = "g30_ppm56_conv125.000_loop_nofilter";
    }
    CHECK(waitFor(35000, [] { return count("/api/v1/sensors/register") >= 2; }));
    // a failing Hub: the error is kept, the token is never shown
    status = 500;
    {
        std::lock_guard<std::mutex> lk(sm);
        cur.state = "normal";
        cur.reasons.clear();
    }
    CHECK(waitFor(6000, [&] { return hub.stats().failed > 0; }));
    CHECK(hub.stats().lastError.find("500") != std::string::npos && hub.stats().lastError.find("s3cret") == std::string::npos);
    CHECK(hub.stats().sent >= 2);

    // off: nothing is sent
    c.hubEnabled = false;
    hub.configure(c);
    const int n0 = (int)reqs.size();
    std::this_thread::sleep_for(std::chrono::milliseconds(2500));
    CHECK((int)reqs.size() == n0);

    // a Hub that is not there
    Config d = c;
    d.hubEnabled = true;
    d.hubUrl = "http://127.0.0.1:1";
    hub.configure(d);
    std::string info2;
    const std::string e = hub.test(info2);
    CHECK(e.find("not reachable") != std::string::npos);

    quit = true;
    shutdown(ls, SHUT_RDWR);
    close(ls);
    srv.join();
    std::printf(failures ? "FAILED\n" : "PASS\n");
    return failures ? 1 : 0;
}
