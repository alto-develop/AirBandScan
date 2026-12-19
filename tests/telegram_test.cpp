// Telegram notifier pieces that need no network.
#include "notify/telegram.h"

#include <cmath>
#include <cstdio>
#include <cstring>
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
    std::printf(failures ? "FAILED\n" : "PASS\n");
    return failures ? 1 : 0;
}
