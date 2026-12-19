// Live Icecast source: the audio of calls as they are received, MP3 over HTTP.
//
// One stream per mount (a single mixed mount, or one per receiver). Several calls
// at the same moment are mixed; between calls the stream carries silence so
// listeners stay connected. The connection is retried every few seconds.
#pragma once

#include "engine/config.h"
#include "engine/freq_registry.h"
#include "engine/live_sink.h"

#include <atomic>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class IcecastStreamer : public LiveAudioSink
{
public:
    struct Settings
    {
        bool enabled = false;
        std::string host = "127.0.0.1", mount = "/airband", user = "source", password, name = "AirBandScan", mode = "mixed";
        int port = 8000, bitrate = 32;
        std::vector<std::string> lists;
        static Settings from(const Config& c);
    };
    struct Stats
    {
        bool enabled = false;
        int streams = 0, connected = 0;
        uint64_t bytes = 0, reconnects = 0;
        std::string lastError;
    };

    explicit IcecastStreamer(const FreqRegistry& reg);
    ~IcecastStreamer() override;

    void configure(const Config& c);
    void push(const std::string& rx, int channelId, double freqHz, const float* audio, size_t n) override;
    void end(const std::string& rx, int channelId) override;
    Stats stats() const;

    // pieces tested on their own
    static std::string base64(const std::string& s);
    static std::string mountFor(const Settings& s, const std::string& rx);
    static std::string request(const Settings& s, const std::string& mount, bool useSource, const std::string& version);

private:
    class Stream;
    void stopAll();

    const FreqRegistry& reg_;
    mutable std::mutex mtx_;
    Settings set_;
    std::map<std::string, std::unique_ptr<Stream>> streams_;
    std::string lastError_;
    friend class Stream;
};
