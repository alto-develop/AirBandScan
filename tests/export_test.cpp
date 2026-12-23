// Export profiles: ZIP archives per list, parts, Telegram to different chats (fake Bot API), cursor, delete_after.
#include "export/exporter.h"
#include "export/zip_writer.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>

namespace fs = std::filesystem;
static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

static int64_t nowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }

static std::string add(RecordingStore& s, double ageHours, double mhz, bool voice, int mp3Bytes, const std::string& label = "")
{
    RecordingInfo r;
    r.startMs = nowMs() - (int64_t)(ageHours * 3600000.0);
    r.freqHz = mhz * 1e6;
    r.voice = voice;
    r.score = voice ? 0.9 : 0.1;
    r.durationMs = 3000;
    r.reason = "t";
    r.label = label;
    r.id = s.makeId(r.startMs, r.freqHz);
    fs::path wav = s.path(r.id, ".wav");
    fs::create_directories(wav.parent_path());
    std::ofstream(wav, std::ios::binary) << std::string(100, 'x');
    std::ofstream(s.path(r.id, ".mp3"), std::ios::binary) << std::string((size_t)mp3Bytes, 'm');
    r.hasMp3 = true;
    s.add(r);
    return r.id;
}

int main()
{
    // zip writer against Python's zipfile
    {
        ZipWriter z;
        std::string e;
        CHECK(z.open("zt.zip", e));
        CHECK(z.addData("a/b.txt", "hello zip", 1700000000000LL, e));
        CHECK(z.addData("empty", "", 1700000000000LL, e));
        CHECK(z.close(e));
        int rc = std::system("python3 -c \"import zipfile;z=zipfile.ZipFile('zt.zip');assert z.testzip() is None;assert z.read('a/b.txt')==b'hello zip';assert z.namelist()==['a/b.txt','empty']\"");
        CHECK(rc == 0);
        CHECK(ZipWriter::crc32((const uint8_t*)"123456789", 9) == 0xCBF43926u);
        std::remove("zt.zip");
    }

    // fake Telegram Bot API: records the chat_id of every upload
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
    std::vector<size_t> sizes;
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
                sizes.push_back(req.size());
            }
            const char* ok = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 11\r\nConnection: close\r\n\r\n{\"ok\":true}";
            send(c, ok, strlen(ok), 0);
            close(c);
        }
    });

    fs::path root = fs::temp_directory_path() / "airbandscan-export-test";
    fs::remove_all(root);
    RecordingStore store;
    store.setRoot((root / "rec").string());
    FreqRegistry reg;
    reg.setDir((root / "lists").string());
    std::string e;
    reg.importCsv("aero", "freq_mhz,label\n121.5,Guard\n118.1,Tower\n", e);
    reg.importCsv("ham", "freq_mhz,label,modulation\n7.1,40m,usb\n14.2,20m,usb\n", e);

    std::string v1 = add(store, 3, 121.5, true, 3000, "Guard");
    std::string v2 = add(store, 2, 118.1, true, 3000);
    std::string h1 = add(store, 2, 7.1, true, 3000);
    std::string h2 = add(store, 1, 14.2, true, 3000);
    std::string oth = add(store, 1, 130.0, true, 3000);        // on no list
    std::string noise = add(store, 1, 121.5, false, 3000);     // not voice
    std::string fresh = add(store, 0.02, 121.5, true, 3000);   // inside the safety margin

    Config c;
    CHECK(c.fromMap({{"telegram_token", "1:TOKEN"}, {"telegram_api_url", "http://127.0.0.1:" + std::to_string(ntohs(a.sin_port))},
                     {"exports_dir", (root / "out").string()}}, e));
    c.exports.push_back({"aero", {{"lists", "aero"}, {"time", "03:00"}, {"telegram_chat", "-100111"}}});
    c.exports.push_back({"ham", {{"lists", "ham"}, {"every_hours", "6"}, {"telegram_chat", "-100222"}, {"keep_dir", "0"}}});
    c.exports.push_back({"all", {{"every_hours", "24"}, {"max_part_mb", "0.1"}, {"with_meta", "1"}}});

    TelegramNotifier tg(store, reg);
    tg.configure(c);
    ExportManager ex(store, reg, tg);
    ex.configure(c);

    ExportProfile aero, ham, all;
    CHECK(ExportProfile::parse("aero", c.exports[0].over, aero, e));
    CHECK(ExportProfile::parse("ham", c.exports[1].over, ham, e));
    CHECK(ExportProfile::parse("all", c.exports[2].over, all, e));
    CHECK(!ExportProfile::parse("x", {{"lists", "a"}}, aero, e));                 // no schedule
    CHECK(!ExportProfile::parse("x", {{"every_hours", "6"}, {"keep_dir", "0"}}, aero, e)); // no destination
    CHECK(!ExportProfile::parse("x", {{"time", "25:00"}}, aero, e));
    CHECK(!ExportProfile::parse("x", {{"every_hours", "6"}, {"bogus", "1"}}, aero, e));

    const int64_t to = nowMs() - 5 * 60 * 1000;
    ExportManager::Status s1, s2, s3;
    CHECK(ex.run(aero, 0, to, s1).empty());
    std::printf("aero: %d calls, %d parts, file %s\n", s1.lastCalls, s1.lastParts, s1.lastFile.c_str());
    CHECK(s1.lastCalls == 2 && s1.lastParts == 1 && fs::exists(s1.lastFile));
    CHECK(std::system(("python3 -c \"import zipfile,sys;z=zipfile.ZipFile(sys.argv[1]);assert z.testzip() is None;n=z.namelist();assert len(n)==3,n;i=z.read('index.csv').decode();assert 'Guard' in i and '121.5000' in i and '130.0' not in i,i\" " + s1.lastFile).c_str()) == 0);

    CHECK(ex.run(ham, 0, to, s2).empty());
    CHECK(s2.lastCalls == 2 && !fs::exists(s2.lastFile));                        // keep_dir = 0: only sent

    CHECK(ex.run(all, 0, to, s3).empty());                                        // voice from every list, split by 100 KB
    std::printf("all: %d calls, %d parts\n", s3.lastCalls, s3.lastParts);
    CHECK(s3.lastCalls == 5 && s3.lastParts == 1);                                // 5 x 3 KB fits one part

    {
        std::lock_guard<std::mutex> lk(m);
        std::printf("telegram uploads: ");
        for (auto& x : chats) std::printf("%s ", x.c_str());
        std::printf("\n");
        CHECK(chats.size() == 2);
        CHECK(std::count(chats.begin(), chats.end(), "-100111") == 1 && std::count(chats.begin(), chats.end(), "-100222") == 1);
    }

    // parts: a big batch against a small part size
    {
        RecordingStore st2;
        st2.setRoot((root / "rec2").string());
        for (int i = 0; i < 10; ++i) add(st2, 3 - i * 0.1, 121.5, true, 20000);
        TelegramNotifier tg2(st2, reg);
        ExportManager ex2(st2, reg, tg2);
        ex2.configure(c);
        ExportProfile big;
        CHECK(ExportProfile::parse("big", {{"time", "03:00"}, {"max_part_mb", "0.1"}}, big, e));  // ~100 KB: 4 files per part
        ExportManager::Status sb;
        CHECK(ex2.run(big, 0, to, sb).empty());
        std::printf("parts: %d calls in %d parts\n", sb.lastCalls, sb.lastParts);
        CHECK(sb.lastCalls == 10 && sb.lastParts >= 2 && sb.lastParts <= 4);

        // delete_after: removes the exported recordings, but not the ones marked Keep
        ExportProfile del;
        CHECK(ExportProfile::parse("del", {{"time", "03:00"}, {"delete_after", "1"}}, del, e));
        RecordingInfo r;
        std::vector<RecordingInfo> all2 = st2.between(0, to);
        st2.setKeep(all2[0].id, true);
        ExportManager::Status sd;
        CHECK(ex2.run(del, 0, to, sd).empty());
        CHECK(st2.between(0, to).size() == 1 && st2.get(all2[0].id, r) && r.keep);
    }

    done = true;
    srv.join();
    close(ls);
    fs::remove_all(root);
    std::printf(failures ? "FAILED\n" : "export_test PASS\n");
    return failures ? 1 : 0;
}
