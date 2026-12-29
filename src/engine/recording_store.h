// On-disk archive of transmissions.
//
//   <dir>/YYYY-MM-DD/<id>.wav   8 kHz mono audio
//   <dir>/YYYY-MM-DD/<id>.mp3   MP3 (voice: on the fly; others: on request)
//   <dir>/YYYY-MM-DD/<id>.spg   narrow-band spectrogram (see SpgHeader)
//   <dir>/YYYY-MM-DD/<id>.meta  key = value metadata
//
// The index is rebuilt from the .meta files at start-up, so the folder can be
// copied, pruned or backed up with ordinary file tools.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

struct RecordingInfo
{
    std::string id;
    int64_t startMs = 0;      // epoch milliseconds
    int     durationMs = 0;
    double  freqHz = 0.0;
    double  peakDb = 0.0;     // peak level above noise (dB)
    double  levelDbfs = 0.0;  // carrier level
    bool    voice = false;
    bool    manual = false;   // voice flag set by the user
    double  score = 0.0;
    double  voicedFrac = 0.0;
    double  levelSpreadDb = 0.0;
    double  modDepth = 0.0;
    std::string reason;
    bool    hasMp3 = false;
    bool    hasWav = true;    // false once wav_policy removed the lossless copy (the MP3 stays)
    bool    hasSpg = false;
    bool    keep = false;     // protected from rotation and bulk delete
    double  vadFrac = -1;                      // share of the call with speech (vad.h); -1 = not measured
    int     vadLeadMs = 0, vadTailMs = 0, vadPauseMs = 0;
    double  snrDb = -1;       // speech against the pauses (VAD), -1 = not measured
    std::string vadEngine;
    double  bw6Hz = -1, bw15Hz = -1;           // occupied bandwidth in the scanner spectrum (digital.h)
    std::string digClass;                      // "", narrow, 12k5, 25k, wide: a guess, see digital.h
    double  hfRatio = -1, flatness = -1, steadyFrac = -1; // classifier features, see classifier.h
    double  jamDb = -1;       // noise shelf above the learned floor while recording (anti-jam); -1 = not measured
    std::string rx;           // receiver that recorded it
    std::string label;        // name of the frequency from the lists at record time
    bool    doubtful = false; // not voice, but close: waits in the review queue
    bool    ruleVoice = false;// voice only because the frequency rule says so
    std::string sigType, sigSource, sigNote, sigState;   // human annotation for the dataset flow (signal_types.h); sigState: "" | confirmed | rejected
    uint64_t bytes = 0;       // size of all files (not stored in .meta)
};

// Binary .spg header (little endian), followed by rows*cols uint8 cells,
// cell value v -> dB = dbMin + v * (dbMax - dbMin) / 255.
#pragma pack(push, 1)
struct SpgHeader
{
    char     magic[4];   // "SPG1"
    uint32_t cols;
    uint32_t rows;
    float    rowsPerSec;
    float    binHz;
    float    dbMin;
    float    dbMax;
    double   centerHz;
};
#pragma pack(pop)

class RecordingStore
{
public:
    void setRoot(const std::string& dir);
    std::string root() const;
    void load();

    // Build a fresh id for a transmission starting at startMs on freqHz.
    std::string makeId(int64_t startMs, double freqHz);
    // Absolute file path for id + extension (".wav", ".mp3", ...). Empty if
    // the id is malformed (protects the web server from path traversal).
    std::string path(const std::string& id, const char* ext) const;

    void add(const RecordingInfo& r); // files must already be written
    bool get(const std::string& id, RecordingInfo& out);

    struct Query
    {
        int  kind = 0;          // 0 = all, 1 = voice, 2 = other, 3 = review (doubtful)
        std::string day;        // "YYYY-MM-DD" (local time); empty = any day
        int  sort = 0;          // 0 = newest first, 1 = best score first
        int  offset = 0;
        int  limit = 100;
        double freqHz = 0.0;    // 0 = any; otherwise +-3 kHz match
        int64_t sinceMs = 0;
    };
    std::vector<RecordingInfo> list(const Query& q, int& total);

    // Recordings with fromMs < start <= toMs, oldest first.
    std::vector<RecordingInfo> between(int64_t fromMs, int64_t toMs);

    bool remove(const std::string& id);
    bool setVoice(const std::string& id, bool voice);
    bool setKeep(const std::string& id, bool keep);
    // Human annotation (type empty = clear). Does not touch voice/keep/rules. Refused for voice recordings.
    bool setSignal(const std::string& id, const std::string& type, const std::string& source, const std::string& note, const std::string& state, std::string& err);
    // Ensure the MP3 exists (encode from the WAV if needed).
    bool ensureMp3(const std::string& id, int kbps, std::string& err);

    // Removes unprotected recordings older than retentionDays, then the oldest
    // ones until the total is within maxBytes. 0 disables either limit.
    int  cleanup(int retentionDays, uint64_t maxBytes = 0); // returns number removed
    // Caps the non-voice class (Spectrum & undecoded): the oldest go first, so a flood of interference cannot push out voice or fill the disk.
    // Voice, To review, Keep and recordings with a signal type are never removed here.
    int  cleanupOther(int maxCount, uint64_t maxBytes);

    // wav_policy: removes the WAV of voice recordings that already have an MP3.
    // mp3Only: all of them; otherwise only those older than wavDays (0 = none).
    // Recordings marked Keep and everything that is not voice (the doubtful and "other"
    // ones are what the classifier is checked against) keep their WAV. A waveform
    // thumbnail (.peaks) is saved first. Returns the freed bytes.
    uint64_t applyWavPolicy(bool mp3Only, int wavDays, int* removed = nullptr);

    // 220 peak levels (0-255) of 16-bit audio: the waveform thumbnail
    static std::string peaksOf(const std::vector<int16_t>& pcm);
    uint64_t totalBytes() const;
    uint64_t version() const { return version_; }
    void counts(int& voice, int& other, int& review);
    std::vector<std::pair<double, int>> frequencies(int kind); // freq -> count
    std::vector<std::pair<std::string, int>> days(int kind);   // newest day first

    struct FreqStat
    {
        double  freqHz = 0.0;
        int     voice = 0, doubtful = 0, other = 0;
        int64_t durationMs = 0;
        double  scoreSum = 0.0;
        int64_t lastMs = 0;
        int     kept = 0;
        int     featN = 0;                 // recordings with measured features
        double  hfSum = 0.0, flatSum = 0.0, steadySum = 0.0;
        int     vadN = 0;                  // recordings with a VAD measurement
        double  vadSum = 0.0;
        int     digN = 0;                  // recordings with a digital-looking class
        std::map<std::string, int> digClasses;
        double  bw6Sum = 0.0;
        int     bwN = 0;
    };
    std::vector<FreqStat> freqTable();

    // Bulk actions on everything within tolHz of freqHz. Kept recordings are
    // never deleted. Return the number of recordings changed.
    // Per receiver: what is in the store now, and what was added since the process started.
    struct RxCounts
    {
        int voice = 0, doubtful = 0, other = 0;
        uint64_t addedVoice = 0, addedDoubtful = 0, addedOther = 0;
    };
    std::map<std::string, RxCounts> byReceiver();
    // Mean speech SNR of the voice recordings since `sinceMs` per receiver: rx -> (mean dB, count).
    std::map<std::string, std::pair<double, int>> snrByReceiver(int64_t sinceMs);

    // Called (outside the store lock) for every recording that was added.
    void setAddListener(std::function<void(const RecordingInfo&)> fn) { std::lock_guard<std::mutex> lk(mtx_); onAdd_ = std::move(fn); }

    int removeByFreq(double freqHz, double tolHz, int kind);
    int markVoiceByFreq(double freqHz, double tolHz);

private:
    bool writeMeta(const RecordingInfo& r);
    uint64_t sizeOnDisk(const std::string& id) const;
    bool removeLocked(const std::string& id);
    std::map<std::string, uint64_t[3]> added_;   // receiver -> voice, doubtful, other added since start
    std::function<void(const RecordingInfo&)> onAdd_;
    std::set<std::string> reserved_; // ids handed out by makeId and not added yet (several receivers)
    void addLocked(const RecordingInfo& r);
    static bool inKind(const RecordingInfo& r, int kind);

    mutable std::mutex mtx_;
    std::string root_ = "recordings";
    std::vector<RecordingInfo> items_; // newest first
    uint64_t version_ = 1;
    int64_t lastIdMs_ = 0;
};
