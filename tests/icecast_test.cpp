// Icecast streamer: helpers plus a fake Icecast server that checks the handshake and the MP3 flow.
#include "notify/icecast.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

int main()
{
    CHECK(IcecastStreamer::base64("source:hackme") == "c291cmNlOmhhY2ttZQ==");
    CHECK(IcecastStreamer::base64("a") == "YQ==");

    IcecastStreamer::Settings s;
    s.password = "pw";
    CHECK(IcecastStreamer::mountFor(s, "r1") == "/airband");
    s.mode = "per_receiver";
    CHECK(IcecastStreamer::mountFor(s, "r1") == "/airband-r1");
    std::string rq = IcecastStreamer::request(s, "/airband-r1", false, "x");
    CHECK(rq.rfind("PUT /airband-r1 HTTP/1.1", 0) == 0);
    CHECK(rq.find("Authorization: Basic c291cmNlOnB3") != std::string::npos);
    CHECK(rq.find("pw") == std::string::npos || rq.find("Basic") != std::string::npos);
    CHECK(IcecastStreamer::request(s, "/m", true, "x").rfind("SOURCE /m", 0) == 0);

    // fake server
    int ls = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons(0);
    CHECK(bind(ls, (sockaddr*)&a, sizeof a) == 0);
    listen(ls, 2);
    socklen_t al = sizeof a;
    getsockname(ls, (sockaddr*)&a, &al);

    std::string head;
    std::string body;
    std::thread srv([&] {
        int c = accept(ls, nullptr, nullptr);
        char buf[4096];
        while (head.find("\r\n\r\n") == std::string::npos)
        {
            ssize_t n = recv(c, buf, sizeof buf, 0);
            if (n <= 0) return;
            head.append(buf, n);
        }
        body = head.substr(head.find("\r\n\r\n") + 4);
        head.resize(head.find("\r\n\r\n"));
        const char* ok = "HTTP/1.1 200 OK\r\n\r\n";
        send(c, ok, strlen(ok), 0);
        timeval tv{4, 0};
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        auto t0 = std::chrono::steady_clock::now();
        while (std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(3000))
        {
            ssize_t n = recv(c, buf, sizeof buf, 0);
            if (n <= 0) break;
            body.append(buf, n);
        }
        close(c);
    });

    FreqRegistry reg;
    Config c;
    std::string err;
    CHECK(c.fromMap({{"icecast_enabled", "1"}, {"icecast_port", std::to_string(ntohs(a.sin_port))},
                     {"icecast_password", "secret"}, {"icecast_bitrate", "32"}}, err));
    IcecastStreamer ic(reg);
    ic.configure(c);
    // a 1 kHz tone as one call, 1 s long, pushed in real time
    for (int i = 0; i < 50; ++i)
    {
        float chunk[160];
        for (int k = 0; k < 160; ++k) chunk[k] = 0.5f * std::sin(2 * M_PI * 1000 * (i * 160 + k) / 8000.0);
        ic.push("main", 1, 121.5e6, chunk, 160);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    ic.end("main", 1);
    srv.join();
    auto st = ic.stats();
    std::printf("head:\n%s\nbody bytes %zu, stats bytes %llu connected %d\n", head.c_str(), body.size(), (unsigned long long)st.bytes, st.connected);
    CHECK(head.rfind("PUT /airband HTTP/1.1", 0) == 0);
    CHECK(head.find("Authorization: Basic c291cmNlOnNlY3JldA==") != std::string::npos);
    CHECK(head.find("secret") == std::string::npos);
    CHECK(body.size() > 8000 && body.size() < 16000); // ~3 s at 4000 B/s
    size_t sync = 0;
    for (size_t i = 0; i + 1 < body.size(); ++i)
        if ((uint8_t)body[i] == 0xFF && ((uint8_t)body[i + 1] & 0xE0) == 0xE0) ++sync;
    CHECK(sync > 20);
    close(ls);
    std::printf(failures ? "FAILED\n" : "icecast_test PASS\n");
    return failures ? 1 : 0;
}
