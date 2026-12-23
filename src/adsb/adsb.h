// ADS-B monitor: reads the aircraft.json of an external decoder (readsb, dump1090-fa, tar1090...)
// and keeps the current picture: table of aircraft, range by bearing, count history.
// The decoder is a separate program on its own SDR; AirBandScan does not decode Mode S itself.
#pragma once

#include "engine/config.h"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct Aircraft
{
    std::string hex, flight, squawk, category;
    bool   hasPos = false;
    double lat = 0, lon = 0;
    int    altFt = -100000;      // -100000 = unknown, 0 on the ground
    bool   ground = false;
    double gs = -1, track = -1, rssi = 0;
    double seen = 0;             // seconds since the last message
    double distKm = -1, bearing = -1;
    long   messages = 0;
};

struct AdsbSnapshot
{
    bool   ok = false;
    std::string error;
    int64_t updatedMs = 0;
    std::vector<Aircraft> aircraft;      // nearest first (those with a position), the others after
    long   messagesTotal = 0;
    double messagesPerSec = 0;
    int    withPos = 0;
    double maxRangeKm[36] = {};          // per 10 degrees of bearing, since local midnight
    double maxRangeTodayKm = 0;
    std::vector<std::pair<int64_t, int>> history; // (ms, aircraft count) once a minute, last 24 h
};

class AdsbMonitor
{
public:
    AdsbMonitor();
    ~AdsbMonitor();
    void configure(const Config& c);
    AdsbSnapshot snapshot() const;
    bool enabled() const;
    bool hasStation() const;
    double stationLat() const;
    double stationLon() const;

    // ---- pieces that are tested on their own ----
    // aircraft.json text -> aircraft (nothing is changed on error)
    static bool parseAircraftJson(const std::string& text, std::vector<Aircraft>& out, long& messages, std::string& err);
    static void distanceBearing(double lat0, double lon0, double lat1, double lon1, double& km, double& bearingDeg);
    // http://host:port/path or a file path
    static bool fetch(const std::string& source, std::string& body, std::string& err);

private:
    void worker();
    void pollOnce();

    mutable std::mutex mtx_;
    std::condition_variable cv_;
    bool enabled_ = false;
    std::string source_;
    double lat_ = 0, lon_ = 0;
    bool hasStation_ = false;
    int intervalS_ = 2;
    AdsbSnapshot snap_;
    long lastMsgs_ = -1;
    int64_t lastMsgsMs_ = 0, lastHistMs_ = 0;
    int dayOfYear_ = -1;
    std::atomic<bool> stop_{false};
    std::thread th_;
};
