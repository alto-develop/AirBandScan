// Scheduled export of recordings into ZIP archives.
//
// Profiles come from [export NAME] sections of the config file:
//   lists         = names of frequency lists (comma separated); empty = every frequency
//   rx            = receiver names (comma separated); empty = every receiver
//   kind          = voice (default) | voice+review | all
//   min_score     = 0..1, only recordings at or above this score
//   time          = HH:MM        once a day (local time), or
//   every_hours   = 1..168       every N hours
//   keep_dir      = 1 (default)  keep the archive in exports_dir/NAME/
//   telegram_chat = chat id      also send the archive to this Telegram chat (the bot token is the global one)
//   max_part_mb   = 1..49 (45)   an archive is split into parts of at most this size
//   with_meta     = 0|1          also add the .meta files
//   delete_after  = 0|1          delete the exported recordings after every destination succeeded (Keep is never deleted)
//
// Each profile exports the recordings that appeared since its previous successful run;
// the position is stored in exports_dir/NAME/.state. Nothing is sent when there is nothing new.
#pragma once

#include "engine/config.h"
#include "engine/freq_registry.h"
#include "engine/recording_store.h"
#include "notify/telegram.h"

#include <atomic>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>

struct ExportProfile
{
    std::string name;
    std::vector<std::string> lists, rx;
    std::string kind = "voice";
    double minScore = 0.0;
    int timeMin = -1;         // minutes after midnight, -1 = not used
    int everyHours = 0;
    bool keepDir = true;
    std::string telegramChat;
    double maxPartMb = 45.0;
    bool withMeta = false;
    bool deleteAfter = false;

    static bool parse(const std::string& name, const std::map<std::string, std::string>& kv, ExportProfile& out, std::string& err);
};

class ExportManager
{
public:
    struct Status
    {
        std::string name;
        bool running = false;
        int64_t lastRunMs = 0;        // last successful run
        int64_t lastAttemptMs = 0;
        int lastCalls = 0, lastParts = 0;
        uint64_t lastBytes = 0;
        uint64_t runs = 0, failures = 0;
        std::string lastError, lastFile;
    };

    ExportManager(RecordingStore& store, FreqRegistry& reg, TelegramNotifier& tg);
    ~ExportManager();

    void configure(const Config& c);              // re-reads the profiles; keeps the state of unchanged ones
    bool runNow(const std::string& name, std::string& err); // queued, the thread does the work
    std::vector<Status> status() const;

    // One export pass for a profile over (fromMs, toMs]. Public so it can be tested; returns "" or an error.
    std::string run(const ExportProfile& p, int64_t fromMs, int64_t toMs, Status& st);
    static std::string stateDir(const std::string& exportsDir, const std::string& name);

private:
    void worker();
    bool due(const ExportProfile& p, const Status& st, int64_t now) const;
    int64_t readCursor(const ExportProfile& p) const;
    void writeCursor(const ExportProfile& p, int64_t cursorMs, int64_t runMs) const;

    RecordingStore& store_;
    FreqRegistry& reg_;
    TelegramNotifier& tg_;
    mutable std::mutex mtx_;
    std::condition_variable cv_;
    std::vector<ExportProfile> profiles_;
    std::map<std::string, Status> status_;
    std::vector<std::string> pending_;
    std::string exportsDir_ = "exports";
    int mp3Kbps_ = 32;
    std::atomic<bool> stop_{false};
    std::thread th_;
};
