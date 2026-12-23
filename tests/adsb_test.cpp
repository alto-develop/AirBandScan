// ADS-B monitor: aircraft.json parsing, distance/bearing, HTTP and file sources, range plot.
#include "adsb/adsb.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <thread>

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

static const char* kJson = R"({ "now" : 1766170000.1, "messages" : 123456,
 "aircraft" : [
  {"hex":"4bb123","flight":"THY1AB  ","alt_baro":35000,"gs":450.2,"track":271.3,"lat":50.80,"lon":30.60,"seen":0.4,"rssi":-18.5,"messages":300,"squawk":"1234","category":"A3","mlat":[],"tisb":[]},
  {"hex":"~abc","alt_baro":"ground","gs":3,"seen":2,"rssi":-30,"messages":5},
  {"hex":"ua0001","flight":"AUI123","alt_baro":12000,"lat":49.84,"lon":24.03,"seen":1.0,"rssi":-22,"track":90,"messages":50},
  {"hex":"old001","flight":"STALE","alt_baro":1000,"lat":50.0,"lon":30.0,"seen":120,"messages":1},
  {"flight":"NOHEX"}
 ]})";

int main()
{
    std::vector<Aircraft> v;
    long msgs = 0;
    std::string err;
    CHECK(AdsbMonitor::parseAircraftJson(kJson, v, msgs, err));
    CHECK(msgs == 123456 && v.size() == 4);   // the entry without "hex" is dropped
    CHECK(v[0].hex == "4bb123" && v[0].flight == "THY1AB" && v[0].altFt == 35000 && v[0].hasPos && v[0].squawk == "1234");
    CHECK(std::fabs(v[0].gs - 450.2) < 0.01 && std::fabs(v[0].rssi + 18.5) < 0.01);
    CHECK(v[1].ground && v[1].altFt == 0 && !v[1].hasPos);
    CHECK(!AdsbMonitor::parseAircraftJson("{\"x\":1}", v, msgs, err) && !err.empty());
    CHECK(!AdsbMonitor::parseAircraftJson("{\"aircraft\":[{\"hex\":", v, msgs, err));
    CHECK(!AdsbMonitor::parseAircraftJson("", v, msgs, err));

    double km, brg;
    AdsbMonitor::distanceBearing(50.4501, 30.5234, 49.8397, 24.0297, km, brg);   // Kyiv -> Lviv
    std::printf("Kyiv-Lviv %.1f km, %.0f deg\n", km, brg);
    CHECK(km > 465 && km < 480 && brg > 255 && brg < 270);
    AdsbMonitor::distanceBearing(0, 0, 1, 0, km, brg);
    CHECK(std::fabs(km - 111.2) < 0.3 && std::fabs(brg) < 0.01);

    // HTTP: plain and chunked
    int ls = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(ls, (sockaddr*)&a, sizeof a);
    listen(ls, 4);
    socklen_t al = sizeof a;
    getsockname(ls, (sockaddr*)&a, &al);
    const std::string url = "http://127.0.0.1:" + std::to_string(ntohs(a.sin_port)) + "/data/aircraft.json";
    std::atomic<int> served{0};
    std::thread srv([&] {
        for (int i = 0; i < 3; ++i)
        {
            int c = accept(ls, nullptr, nullptr);
            char buf[2048];
            recv(c, buf, sizeof buf, 0);
            std::string body = kJson, resp;
            if (i == 0) resp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n" + body;
            else if (i == 1)
            {
                char h[32];
                std::snprintf(h, sizeof h, "%zx\r\n", body.size() / 2);
                resp = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n" + std::string(h) + body.substr(0, body.size() / 2) + "\r\n";
                std::snprintf(h, sizeof h, "%zx\r\n", body.size() - body.size() / 2);
                resp += h + body.substr(body.size() / 2) + "\r\n0\r\n\r\n";
            }
            else resp = "HTTP/1.1 404 Not Found\r\n\r\nnope";
            send(c, resp.data(), resp.size(), 0);
            close(c);
            ++served;
        }
    });
    std::string body;
    CHECK(AdsbMonitor::fetch(url, body, err) && body == kJson);
    CHECK(AdsbMonitor::fetch(url, body, err) && body == kJson);   // chunked
    CHECK(!AdsbMonitor::fetch(url, body, err) && err.find("404") != std::string::npos);
    srv.join();
    close(ls);
    CHECK(!AdsbMonitor::fetch(url, body, err) && err.find("cannot connect") != std::string::npos);

    // file source: fresh and missing
    std::ofstream("adsb_t.json") << kJson;
    CHECK(AdsbMonitor::fetch("adsb_t.json", body, err) && body == kJson);
    CHECK(!AdsbMonitor::fetch("no_such_adsb.json", body, err));

    // the monitor: position, distance, range plot, stale entries dropped
    Config c;
    c.adsbEnabled = true;
    c.adsbSource = "adsb_t.json";
    c.adsbLat = 50.4501;
    c.adsbLon = 30.5234;
    c.adsbIntervalS = 1;
    {
        AdsbMonitor m;
        m.configure(c);
        AdsbSnapshot s;
        for (int i = 0; i < 40; ++i)
        {
            s = m.snapshot();
            if (s.ok) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        CHECK(s.ok && s.aircraft.size() == 3 && s.withPos == 2);        // STALE (seen 120 s) is gone
        CHECK(s.aircraft[0].hex == "4bb123" && s.aircraft[0].distKm > 35 && s.aircraft[0].distKm < 45);   // nearest first
        CHECK(s.aircraft[1].hex == "ua0001" && s.aircraft[1].distKm > 465);
        CHECK(s.aircraft[2].distKm < 0);                                // no position: last
        CHECK(s.maxRangeTodayKm > 465 && s.messagesTotal == 123456);
        int sector = (int)(s.aircraft[1].bearing / 10);
        CHECK(s.maxRangeKm[sector] > 465);
        CHECK(!s.history.empty());
        c.adsbSource = "no_such_adsb.json";
        m.configure(c);
        for (int i = 0; i < 40 && m.snapshot().error.empty(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        CHECK(!m.snapshot().ok && !m.snapshot().error.empty());
    }
    std::remove("adsb_t.json");
    std::printf(failures ? "FAILED\n" : "adsb_test PASS\n");
    return failures ? 1 : 0;
}
