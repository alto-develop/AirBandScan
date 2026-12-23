// Telegram notifier pieces that need no network.
#include "notify/telegram.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <atomic>
#include <thread>
#include <mutex>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

static RecordingInfo rec(double mhz, int kind, double score, int64_t ms)
{
    RecordingInfo r;
    r.freqHz = mhz * 1e6;
    r.voice = kind == 1;
    r.doubtful = kind == 2;
    r.score = score;
    r.durationMs = ms;
    r.startMs = 1700000000000LL;
    return r;
}

int main()
{
    FreqRegistry reg;
    reg.setDir("tgtest_lists");
    std::string e;
    reg.importCsv("tg", "freq_mhz,label,rule\n121.500,Guard,auto\n134.475,Tower,ignore\n", e);

    TelegramNotifier::Settings s;
    s.enabled = true;
    // filter classes
    CHECK(TelegramNotifier::matches(s, rec(125, 1, 0.9, 5000), reg));
    CHECK(!TelegramNotifier::matches(s, rec(125, 2, 0.4, 5000), reg));
    CHECK(!TelegramNotifier::matches(s, rec(125, 0, 0.1, 5000), reg));
    s.filter = "voice+review";
    CHECK(TelegramNotifier::matches(s, rec(125, 2, 0.4, 5000), reg));
    CHECK(!TelegramNotifier::matches(s, rec(125, 0, 0.1, 5000), reg));
    s.filter = "all";
    CHECK(TelegramNotifier::matches(s, rec(125, 0, 0.1, 5000), reg));
    // score and duration
    s.filter = "voice";
    s.minScore = 0.8;
    CHECK(!TelegramNotifier::matches(s, rec(125, 1, 0.7, 5000), reg));
    s.minScore = 0;
    CHECK(!TelegramNotifier::matches(s, rec(125, 1, 0.9, 1500), reg));   // shorter than 2 s
    // list restriction: only frequencies of the named list; "ignore" entries do not count
    s.lists = {"tg"};
    CHECK(TelegramNotifier::matches(s, rec(121.5015, 1, 0.9, 5000), reg));   // within 4 kHz
    CHECK(!TelegramNotifier::matches(s, rec(125, 1, 0.9, 5000), reg));
    CHECK(!TelegramNotifier::matches(s, rec(134.475, 1, 0.9, 5000), reg));
    s.lists = {"nolist"};
    CHECK(!TelegramNotifier::matches(s, rec(121.5, 1, 0.9, 5000), reg));

    // caption
    RecordingInfo r = rec(121.5, 1, 0.91, 8400);
    r.label = "Guard";
    r.rx = "north";
    r.ruleVoice = true;
    std::string c = TelegramNotifier::caption(r);
    CHECK(c.find("121.5000 MHz · Guard") != std::string::npos);
    CHECK(c.find("8.4 s") != std::string::npos && c.find("north") != std::string::npos);
    CHECK(c.find("frequency rule") != std::string::npos);

    // curl config quoting: a quote or newline in a label cannot start a new directive
    CHECK(TelegramNotifier::curlQuote("a\"b\\c\nd") == "\"a\\\"b\\\\c\\nd\"");

    // spectrogram: 40 rows x 64 bins, bin 187.5 Hz -> 12 kHz span = 64 bins
    {
        const uint32_t cols = 64, rows = 40;
        unsigned char h[36] = {};
        std::memcpy(h, "SPG1", 4);
        std::memcpy(h + 4, &cols, 4);
        std::memcpy(h + 8, &rows, 4);
        float rps = 25, bin = 187.5f, lo = -90, hi = -20;
        std::memcpy(h + 12, &rps, 4);
        std::memcpy(h + 16, &bin, 4);
        std::memcpy(h + 20, &lo, 4);
        std::memcpy(h + 24, &hi, 4);
        std::ofstream f("tgtest.spg", std::ios::binary);
        f.write((const char*)h, 36);
        for (uint32_t y = 0; y < rows; ++y)
            for (uint32_t x = 0; x < cols; ++x) f.put((char)(x == 32 ? 255 : 20));   // a carrier line in the middle
        f.close();
        Image img = TelegramNotifier::spectrogram("tgtest.spg");
        CHECK(!img.empty() && img.ch == 3 && img.w == 40 * 6 && img.h == 64);
        // the carrier row is bright, the rest dark
        int yMid = img.h - 1 - 32;
        const uint8_t* bright = img.row(yMid) + 10 * 3;
        const uint8_t* dark = img.row(5) + 10 * 3;
        CHECK(bright[0] + bright[1] + bright[2] > 3 * dark[0] + 3 * dark[1] + 3 * dark[2] + 300);
        CHECK(TelegramNotifier::spectrogram("does-not-exist.spg").empty());
        std::remove("tgtest.spg");
    }

    {
        // Nothing listens on port 1: curl (7). The error must say that Telegram is unreachable and never show the token.
        Config c;
        std::string e;
        CHECK(c.fromMap({{"telegram_enabled", "1"}, {"telegram_token", "123:SECRETTOKEN"}, {"telegram_chat", "1"},
                         {"telegram_api_url", "http://127.0.0.1:1"}}, e));
        CHECK(!c.fromMap({{"telegram_proxy", "ftp://x"}}, e));
        CHECK(c.fromMap({{"telegram_proxy", "socks5h://u:p@127.0.0.1:1"}}, e) && c.telegramProxy == "socks5h://u:p@127.0.0.1:1");
        CHECK(c.fromMap({{"telegram_proxy", ""}}, e));
        FreqRegistry r2;
        RecordingStore st;
        TelegramNotifier n(st, r2);
        n.configure(c);
        std::string res = n.sendTest();
        std::printf("unreachable: %s\n", res.c_str());
        CHECK(res.find("not reachable") != std::string::npos);
        CHECK(res.find("SECRETTOKEN") == std::string::npos);
    }
    {
        // [telegram NAME] groups: config round trip, rx filter, and routing to different chats (fake Bot API).
        int ls = socket(AF_INET, SOCK_STREAM, 0);
        int one = 1;
        setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(ls, (sockaddr*)&a, sizeof a);
        listen(ls, 8);
        socklen_t al = sizeof a;
        getsockname(ls, (sockaddr*)&a, &al);
        std::mutex m;
        std::vector<std::string> chats;
        std::atomic<bool> done{false};
        std::thread srv([&] {
            while (!done)
            {
                timeval tv{0, 200000};
                fd_set fs_;
                FD_ZERO(&fs_);
                FD_SET(ls, &fs_);
                if (select(ls + 1, &fs_, nullptr, nullptr, &tv) <= 0) continue;
                int c = accept(ls, nullptr, nullptr);
                std::string req;
                char buf[65536];
                size_t need = 0, hdr = 0;
                while (true)
                {
                    ssize_t n = recv(c, buf, sizeof buf, 0);
                    if (n <= 0) break;
                    req.append(buf, n);
                    if (!hdr && (hdr = req.find("\r\n\r\n")) != std::string::npos)
                    {
                        hdr += 4;
                        size_t k = req.find("Content-Length:");
                        if (k == std::string::npos) k = req.find("content-length:");
                        need = k == std::string::npos ? 0 : (size_t)std::atoll(req.c_str() + k + 15);
                    }
                    if (hdr && req.size() >= hdr + need) break;
                }
                size_t k = req.find("name=\"chat_id\"");
                if (k != std::string::npos)
                {
                    k = req.find("\r\n\r\n", k) + 4;
                    std::lock_guard<std::mutex> lk(m);
                    chats.push_back(req.substr(k, req.find("\r\n", k) - k));
                }
                const char* ok = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 11\r\nConnection: close\r\n\r\n{\"ok\":true}";
                send(c, ok, strlen(ok), 0);
                close(c);
            }
        });

        std::filesystem::path root = std::filesystem::temp_directory_path() / "airbandscan-tg-groups";
        std::filesystem::remove_all(root);
        FreqRegistry reg;
        reg.setDir((root / "lists").string());
        std::string e;
        reg.importCsv("aero", "freq_mhz,label\n121.5,Guard\n", e);
        reg.importCsv("ham", "freq_mhz,label,modulation\n7.1,40m,usb\n14.2,20m,usb\n", e);
        RecordingStore st;
        st.setRoot((root / "rec").string());

        const std::string cfgPath = (root / "t.conf").string();
        {
            Config c;
            CHECK(c.fromMap({{"telegram_enabled", "1"}, {"telegram_token", "1:TOKEN"}, {"telegram_api_url", "http://127.0.0.1:" + std::to_string(ntohs(a.sin_port))}}, e));
            c.telegramTargets.push_back({"aero", {{"chat", "-100111"}, {"lists", "aero"}, {"rx", "main"}, {"image", "0"}}});
            c.telegramTargets.push_back({"ham", {{"chat", "-100222"}, {"lists", "ham"}, {"filter", "voice+review"}, {"image", "0"}}});
            c.telegramTargets.push_back({"bad", {{"lists", "ham"}}});
            std::filesystem::create_directories(root);
            CHECK(c.save(cfgPath));
            Config d;
            CHECK(d.load(cfgPath, e));
            CHECK(d.telegramTargets.size() == 3 && d.telegramTargets[1].over.at("chat") == "-100222");
            Config fr;
            CHECK(d.forReceiver("", fr, e) && fr.telegramTargets.empty());
            TelegramNotifier::Settings s;
            CHECK(!TelegramNotifier::Settings::fromSpec(d, "bad", d.telegramTargets[2].over, s, e));   // no chat
            CHECK(!TelegramNotifier::Settings::fromSpec(d, "x", {{"chat", "1"}, {"nope", "1"}}, s, e));
            CHECK(TelegramNotifier::Settings::fromSpec(d, "aero", d.telegramTargets[0].over, s, e) && s.rx.size() == 1 && s.chat == "-100111");

            auto mk = [&](double mhz, const char* rx, bool voice, bool doubt) {
                RecordingInfo r;
                static int seq = 0;
                r.startMs = 1700000000000LL + 1000LL * (++seq);
                r.freqHz = mhz * 1e6;
                r.voice = voice;
                r.doubtful = doubt;
                r.score = 0.9;
                r.durationMs = 5000;
                r.rx = rx;
                r.id = st.makeId(r.startMs, r.freqHz);
                std::filesystem::path w = st.path(r.id, ".wav");
                std::filesystem::create_directories(w.parent_path());
                std::ofstream(w, std::ios::binary) << std::string(100, 'x');
                return r;
            };
            RecordingInfo r1 = mk(121.5, "main", true, false), r2 = mk(121.5, "rx2", true, false), r3 = mk(7.1, "rx3", false, true),
                          r4 = mk(14.2, "rx3", true, false), r5 = mk(130.0, "main", true, false);
            CHECK(!TelegramNotifier::matches(s, r2, reg));   // aero group takes rx main only
            CHECK(TelegramNotifier::matches(s, r1, reg));

            TelegramNotifier n(st, reg);
            n.configure(d);
            auto ts = n.targetStats();
            CHECK(ts.size() == 2 && ts[0].first == "aero" && ts[1].first == "ham");   // "bad" is dropped
            for (auto* r : {&r1, &r2, &r3, &r4, &r5}) n.onRecording(*r);
            for (int i = 0; i < 100; ++i)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                std::lock_guard<std::mutex> lk(m);
                if (chats.size() >= 3) break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(600));
            std::lock_guard<std::mutex> lk(m);
            int a1 = 0, a2 = 0;
            for (auto& x : chats) { a1 += x == "-100111"; a2 += x == "-100222"; }
            std::printf("groups: aero %d, ham %d, total %zu\n", a1, a2, chats.size());
            CHECK(a1 == 1);          // r1 only
            CHECK(a2 == 2);          // r3 (doubtful, allowed) and r4
            CHECK(chats.size() == 3);
            CHECK(n.sendTest("nope").find("no such target") != std::string::npos);
        }
        done = true;
        srv.join();
        close(ls);
    }
    std::printf(failures ? "FAILED\n" : "PASS\n");
    return failures ? 1 : 0;
}
