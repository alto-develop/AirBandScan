// Telegram notifications: audio + spectrogram of selected recordings.
//
// HTTPS is done by the `curl` command line tool (one process per message), so
// the program needs no TLS library. The bot token never appears on a command
// line: it goes into a temporary curl config file that only the owner can read.
#pragma once

#include "engine/config.h"
#include "engine/freq_registry.h"
#include "engine/recording_store.h"
#include "sat/image.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class TelegramNotifier
{
public:
    struct Settings
    {
        bool enabled = false;
        std::string name = "main";
        std::vector<std::string> rx; // empty = any receiver
        std::string token, chat, filter = "voice", apiUrl = "https://api.telegram.org", proxy;
        std::vector<std::string> lists; // empty = any frequency
        double minScore = 0.0, minDurationS = 2.0;
        int perMin = 6;
        bool image = true;
        int mp3Kbps = 32;
        static Settings from(const Config& c);
        // A [telegram NAME] section: the global settings (token, proxy ...) with the keys of the section on top.
        static bool fromSpec(const Config& c, const std::string& name, const std::map<std::string, std::string>& over, Settings& out, std::string& err);
    };

    struct Stats
    {
        bool enabled = false;
        uint64_t sent = 0, failed = 0, skipped = 0, filtered = 0;
        std::string lastError;
    };

    TelegramNotifier(RecordingStore& store, FreqRegistry& reg);
    ~TelegramNotifier();

    void configure(const Config& c);
    void onRecording(const RecordingInfo& r); // store listener
    Stats stats() const; // sum over all targets
    std::vector<std::pair<std::string, Stats>> targetStats() const;
    // Sends a short text message and returns "" or the error text.
    std::string sendTest(const std::string& target = ""); // "" = every target; errors are joined
    // Sends a file to any chat with the configured bot (used by the exports). "" or the error text.
    // A single file may be up to 50 MB (Bot API limit).
    std::string sendDocumentTo(const std::string& chat, const std::string& path, const std::string& name, const std::string& caption);
    bool hasToken() const;

    // ---- pieces that are tested on their own ----
    static bool matches(const Settings& s, const RecordingInfo& r, const FreqRegistry& reg);
    static std::string caption(const RecordingInfo& r);
    static std::string curlQuote(const std::string& s);
    static Image spectrogram(const std::string& spgPath); // empty on error

private:
    struct File { std::string field, path, mime, name; };
    std::string call(const std::string& method, const std::vector<std::pair<std::string, std::string>>& fields,
                     const std::vector<File>& files, std::string& response, int maxTimeS = 60);
    void worker();
    void process(const std::string& target, const RecordingInfo& r);
    void noteError(const std::string& target, const std::string& e);
    struct Target
    {
        Settings set;
        std::deque<int64_t> sentAt;
        Stats stats;
        uint64_t skippedAnnounced = 0;
    };
    Target* find(const std::string& name); // mtx_ held

    RecordingStore& store_;
    FreqRegistry& reg_;
    mutable std::mutex mtx_;
    std::condition_variable cv_;
    std::atomic<bool> forceIpv4_{false};
    Settings set_;                  // global part (token, api, proxy, mp3 bitrate)
    std::vector<Target> targets_;   // "main" (telegram_chat) and every [telegram NAME]
    std::deque<std::pair<std::string, RecordingInfo>> queue_; // target name, recording
    std::atomic<bool> stop_{false};
    std::atomic<uint64_t> seq_{0};
    std::thread th_;
};
