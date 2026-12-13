// Checks disk rotation, the Keep flag and selection of an SDR by serial.
#include "engine/recording_store.h"
#include "sdr/sdr_source.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

// A recording with a 1000-byte WAV, ageDays old.
static std::string add(RecordingStore& s, double ageDays)
{
    using namespace std::chrono;
    RecordingInfo r;
    r.startMs = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count()
                - (int64_t)(ageDays * 86400000.0);
    r.freqHz = 121.5e6;
    r.id = s.makeId(r.startMs, r.freqHz);
    fs::path wav = s.path(r.id, ".wav");
    fs::create_directories(wav.parent_path());
    std::ofstream(wav, std::ios::binary) << std::string(1000, 'x');
    s.add(r);
    return r.id;
}

static bool has(RecordingStore& s, const std::string& id)
{
    RecordingInfo r;
    return s.get(id, r);
}

int main()
{
    const fs::path dir = fs::temp_directory_path() / "airbandscan_store_test";
    fs::remove_all(dir);

    RecordingStore s;
    s.setRoot(dir.string());
    const std::string a = add(s, 4), b = add(s, 3), c = add(s, 2), d = add(s, 1);
    const uint64_t one = s.totalBytes() / 4;
    CHECK(one > 1000);

    CHECK(s.cleanup(0, 0) == 0);                     // no limits: nothing removed
    CHECK(s.setKeep(a, true));
    CHECK(s.cleanup(0, one * 2 + one / 2) == 2);     // oldest unprotected go first
    CHECK(has(s, a) && !has(s, b) && !has(s, c) && has(s, d));
    CHECK(!fs::exists(s.path(b, ".wav")));

    RecordingStore reloaded;                         // Keep survives a restart
    reloaded.setRoot(dir.string());
    reloaded.load();
    RecordingInfo r;
    CHECK(reloaded.get(a, r) && r.keep);
    CHECK(reloaded.totalBytes() > 0);

    CHECK(reloaded.cleanup(2, 0) == 0);              // too old, but kept
    CHECK(reloaded.setKeep(a, false));
    CHECK(reloaded.cleanup(2, 0) == 1);              // age limit
    CHECK(!has(reloaded, a) && has(reloaded, d));

    const std::vector<SdrDeviceInfo> devs{{0, "rtl", "00000056"}, {1, "rtl", "00000031"}};
    CHECK(findDeviceBySerial(devs, "00000031") == 1);
    CHECK(findDeviceBySerial(devs, "31") == -1);
    CHECK(findDeviceBySerial({}, "00000031") == -1);

    fs::remove_all(dir);
    std::printf(failures ? "FAILED\n" : "PASS\n");
    return failures ? 1 : 0;
}
