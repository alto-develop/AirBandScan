// Optional push of the interference state to the RF Analytics Hub (REST: /api/v1/sensors/register,
// /api/v1/telemetry, /api/v1/sensors/{id}/heartbeat). Off by default; a failing Hub never disturbs the scanner.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct Config;

// What one receiver ("sensor") reports; filled by App::hubSensors(), also served as /api/interference.
struct HubSensor
{
    std::string sensorId, receiver, device, hardwareProfile, band, calibration, antenna, filter, site, independenceGroup, physicalDeviceId;
    double loMhz = 0, hiMhz = 0, gainDb = -1, ppm = 0, converterMhz = 0, fs = 0;
    std::string state = "unknown", validity = "invalid", notes, gainNote;
    double score = 0, clipPct = -1, jam = 0, jamMax = 0;
    bool overloadRecent = false, coincidence = false, running = false;
    uint64_t overloadsTotal = 0, overloadsMin = 0;
    int gainLevel = 0, silenced = 0;
    std::vector<std::string> reasons;
    std::string silencedJson;   // "[...]" for /api/interference only
    std::string zonesJson;      // "[...]" interference zones of this receiver's range and their state (telemetry metrics.zones)
    std::string zonesSig;       // changes whenever a zone changes state, so the telemetry goes out at once
};

class HubReporter
{
public:
    struct Stats
    {
        bool enabled = false;
        std::string url, lastError, hubVersion;
        bool authEnabled = false;
        int64_t lastOkMs = 0, lastTryMs = 0;
        uint64_t sent = 0, failed = 0;
        std::vector<std::pair<std::string, std::string>> sensors;   // id, "registered" / error text
    };
    using Provider = std::function<std::vector<HubSensor>()>;

    HubReporter() = default;
    ~HubReporter();
    void setProvider(Provider p);
    void configure(const Config& c);
    Stats stats() const;
    // GET /api/v1/status; "" = reachable (info = what the Hub said), otherwise the reason.
    std::string test(std::string& info);

    static std::string telemetryJson(const HubSensor& s, const std::string& iso, double validForS);
    static std::string registerJson(const HubSensor& s);
    static std::string isoTime(int64_t ms);

private:
    struct Track
    {
        bool registered = false;
        std::string profile, sig, error;
        int64_t lastTel = 0, lastBeat = 0, lastReg = 0;
    };
    void worker();
    void tick();
    std::string http(const std::string& method, const std::string& path, const std::string& body, int& code, std::string& resp);
    std::string scrub(std::string s) const;

    mutable std::mutex mtx_;
    bool enabled_ = false;
    std::string url_, token_;
    int intervalS_ = 10;
    Provider provider_;
    std::map<std::string, Track> track_;
    Stats st_;
    int64_t backoffUntil_ = 0;
    int fails_ = 0;
    std::atomic<bool> stop_{false};
    std::condition_variable cv_;
    std::thread thread_;
    std::atomic<uint64_t> seq_{0};
};
