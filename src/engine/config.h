// Runtime configuration: a flat key = value file (airband.conf) that the web
// Settings page reads and writes. Every field has a sensible airband default.
#pragma once

#include <map>
#include <mutex>
#include <string>
#include <vector>

struct FreqRange
{
    double lo = 0.0; // Hz
    double hi = 0.0; // Hz
    bool contains(double f) const { return f >= lo && f <= hi; }
};

struct Config
{
    // ---- SDR device ----
    std::string device = "rtlsdr"; // rtlsdr | rtltcp | airspy | airspyhf | sdrplay | hackrf | pluto | wav
    int    deviceIndex = 0;
    std::string deviceSerial;      // non-empty: pick the SDR by serial, not index
    double sampleRate = 2.4e6;
    int sdrplayIfgr = -1, sdrplayLna = -1; // SDRplay gain stages by hand, -1 = from gain_db
    double gainDb = 40.0;          // < 0 = automatic gain
    double ppm = 0.0;
    bool   biasTee = false;
    std::string rtlTcpAddress = "127.0.0.1:1234"; // rtl_tcp server host:port
    std::string plutoUri;          // PlutoSDR: "ip:192.168.2.1", "usb:1.4.5"; empty = auto
    std::string wavPath;           // IQ WAV file (device = wav)
    double wavCenterHz = 120.0e6;  // what the IQ file was centred on

    // ---- Scanning (rtl-sdr-scanner-cpp style) ----
    std::vector<FreqRange> ranges{{118.0e6, 137.0e6}};
    // Data channels (ACARS / VDL2) are never recorded: this is a voice recorder.
    std::vector<FreqRange> ignored{
        {131.523e6, 131.527e6},   // ACARS (Europe)
        {131.548e6, 131.552e6},   // ACARS primary
        {131.723e6, 131.727e6},   // ACARS
        {131.823e6, 131.827e6},   // ACARS
        {136.700e6, 136.975e6},   // VDL2 / data
    };
    double channelStepHz = 25000.0 / 3.0; // snap to the 8.33 kHz airband raster
    double channelBwHz   = 8000.0;        // channel filter (total width)
    std::string modulation = "am";        // am | nfm (narrow-band FM) | usb | lsb | cw | auto (HF by band)
    double converterHz = 0.0;             // upconverter / downconverter LO: the SDR is tuned to frequency + this
    double startLevelDb  = 6.0;           // open a transmission (dB above noise)
    double stopLevelDb   = 3.0;           // keep it alive while above this
    int    dwellMs       = 500;           // time on each range when idle
    int    timeoutMs     = 1200;          // silence that ends a transmission
    int    minDurationMs = 500;           // shorter bursts are discarded
    int    maxDurationS  = 120;           // split very long transmissions
    int    prerollMs     = 300;           // audio kept from before detection
    int    noiseLearnMs  = 1500;          // initial noise learning per range

    // ---- Voice classification ----
    double voiceThreshold = 0.50; // 0..1 score needed to count as voice
    // Between this and voiceThreshold a signal is "doubtful": it goes to the
    // review queue instead of the voice list. >= voiceThreshold disables the band.
    double doubtfulThreshold = 0.30;
    std::string vadEngine = "builtin"; // off | builtin: speech activity measured and recorded, decisions unchanged

    // ---- Frequency lists (CSV files, see freq_registry.h) ----
    // search: scan the ranges, record everything except "ignore" entries
    // lists:  record only the frequencies in the active lists (windows follow them)
    // new:    scan the ranges, skip everything already in the active lists
    std::string scanMode = "search";
    std::string activeLists;       // comma separated names; empty = all lists
    std::string listsDir = "lists";

    // ---- Output ----
    std::string recordingsDir = "recordings";
    bool   mp3Auto = true;   // encode an MP3 next to each voice WAV
    int    mp3Bitrate = 32;  // kbps (8 kHz mono -> MPEG-2.5)
    std::string wavPolicy = "keep"; // keep | mp3_only: drop the WAV of voice recordings once the MP3 exists
    // ---- anti-jam (see engine/quarantine.h and the README) ----
    double centerAvoidKhz = 0;      // lists mode: keep the centre (DC spike) at least this far from every list frequency; 0 = off
    bool   antijamAdapt = false;    // per receiver: subtract a raised noise shelf from the detection level
    double antijamMaxDb = 15.0;     // largest compensation
    bool   antijamGain = false;     // per receiver: lower the gain by itself while the jamming lasts
    double antijamGainTriggerDb = 10;   // noise shelf that counts as jamming
    double antijamGainFloorDb = 12;     // largest total reduction of gain_db / IF gain
    double antijamGainStepDb = 3;
    int    antijamGainOverloads = 20;   // device overload events within the hold time that count as trouble (0 = any new event)
    int    antijamGainHoldS = 60;       // jamming must last this long before a step
    int    antijamGainRecoverS = 900;   // calm this long before one step back (doubles when the trouble returns)
    int    antijamLnaMax = 3;           // SDRplay: highest LNA state the guard may use (RSP1: 3)
    bool   quarantine = false;      // global: silence frequencies that keep producing steady non-voice signals
    int    quarantineStrikes = 3;   // such recordings in a row before the frequency is silenced
    int    quarantineMinutes = 30;  // first pause, doubled after every repeat
    int    quarantineMaxMinutes = 480;
    int    quarantineReleaseQuietMin = 0;   // global, opt-in (0 = off): a pause is lifted early when no detection was swallowed for this many minutes
    int    quarantineLevelDecayMin = 0;     // global, opt-in (0 = off): every this many quiet minutes the repeat level (pause doubling) and stale strikes fall by one
    int    quarantineRepeatCount = 0;       // global, opt-in (0 = off): this many non-voice recordings on one frequency within the window pause it, even if each one is a short, pulsed or unsteady signal
    int    quarantineRepeatWindowMin = 10;  // the window for quarantine_repeat_count
    int    quarantineClearedTtlMin = 10;    // global: how long a lifted zone is reported as CLEARED (Hub telemetry, /api/antijam)
    bool   listsInRanges = false;        // per receiver, lists mode: scan only the list frequencies inside `ranges`
    // Identity of this receiver for /api/interference (RF Analytics Hub): sensor_id, antenna, filter per receiver, site global.
    std::string sensorId;                // empty = "abs_" + receiver name
    std::string antenna, filter;         // free text, only reported
    std::string site;                    // global: where the station stands
    std::string independenceGroup;       // receivers on one antenna/amplifier/splitter share a group (default: the site)
    std::string hardwareProfile;         // reported to the Hub (default: from the device)
    // RF Analytics Hub (global, off by default)
    bool        hubEnabled = false;
    std::string hubUrl;                  // e.g. http://192.168.1.10:8084
    std::string hubToken;                // optional Bearer token
    int         hubIntervalS = 10;
    int    quarantineVoiceGuardH = 6;    // global: a frequency with voice/doubtful/Keep recordings in the last N hours is never paused (0 = off)
    bool   ignoreWideband = false;       // global, opt-in: weak steady "ghosts" that open neighbouring channels together silence their neighbourhood
    double widebandRadiusKhz = 25;       // width of the silenced neighbourhood (each side)
    // Dataset capture (docs/DATASET_SPEC.md): off by default. Per receiver:
    bool   datasetCapture = false;       // keep a decimated IQ clip of reliable non-voice transmissions in the quarantine
    double datasetClipS = 4;             // clip length (seconds)
    double datasetWindowKhz = 25;        // width of the captured IQ window around the channel (kHz)
    std::vector<FreqRange> datasetNonvoice;   // operator-declared non-voice ranges: capture also when the classifier is unsure
    // Global:
    std::string datasetDir = "dataset";
    double datasetQuarantineMb = 1024;
    int    datasetMaxPerFreq = 5;        // global: unlabeled clips of one channel (1 kHz) kept in the quarantine; more are not stored (0 = no limit)
    int    datasetQuarantineDays = 7;
    bool   datasetBench = false;         // per receiver, prototype: a side listener decimates the raw IQ to measure its cost (writes nothing)
    bool   ignoreSkirt = false;          // global, opt-in (needs ignore_wideband): neighbouring paused zones merge into one wide "skirt" (spur comb of a strong carrier, TV sound)
    double skirtMergeKhz = 100;          // zones whose edges are at most this far apart are merged
    double skirtMaxKhz = 250;            // largest half-width of a merged skirt
    double widebandMaxPeakDb = 12;       // only detections this weak (dB above noise) are swallowed; a strong call always gets through
    bool   voiceBandFilter = false;      // per receiver: second opinion on the 120-1100 Hz speech band for recordings the classifier called "not voice"
    bool   ruleVoiceNeedsSpeech = false; // per receiver: a frequency rule `voice` does not make a recording voice when the VAD found no speech in it at all
    int    wavDays = 0;      // with keep: drop the WAV of voice recordings older than this many days (0 = never)
    // ---- Telegram notifications (global) ----
    bool        telegramEnabled = false;
    std::string telegramToken;
    std::string telegramChat;          // chat id, @channel or user id
    std::string telegramFilter = "voice"; // voice | voice+review | all
    std::string telegramLists;         // comma separated list names; empty = any frequency
    double      telegramMinScore = 0.0;
    double      telegramMinDurationS = 2.0;
    int         telegramPerMin = 6;    // calls per minute; the rest is counted as skipped
    bool        telegramImage = true;  // spectrogram picture before the audio
    std::string telegramApiUrl = "https://api.telegram.org";
    std::string telegramProxy;          // http://host:port, socks5h://user:pass@host:port ... empty = direct

    // ---- Icecast live stream (global) ----
    bool        icecastEnabled = false;
    std::string icecastHost = "127.0.0.1";
    int         icecastPort = 8000;
    std::string icecastMount = "/airband";
    std::string icecastUser = "source";
    std::string icecastPassword;
    std::string icecastName = "AirBandScan";
    int         icecastBitrate = 32;            // kbps, mono, 16 kHz
    std::string icecastMode = "mixed";          // mixed: one mount | per_receiver: mount-<receiver>
    std::string icecastLists;                   // only frequencies of these lists; empty = everything

    bool   keepOther = true; // keep audio + spectrogram of non-voice signals
    int    retentionDays = 0; // 0 = keep forever
    double maxStorageGb = 0.0;     // 0 = no limit; oldest recordings go first
    int    maxOtherCount = 0;      // global, opt-in (0 = off): at most this many non-voice recordings (Spectrum & undecoded); the oldest go first
    double maxOtherGb = 0.0;       // global, opt-in (0 = off): the same by size. Voice, To review, Keep and labelled recordings are never touched

    // ---- Satellites (SSTV / Meteor-M LRPT; the SDR is used by one or the other) ----
    std::string runMode = "scanner";  // scanner | satellite: what runs (and autostarts)
    std::string satMode = "sstv";     // sstv | lrpt
    double satFreqHz = 145.800e6;     // ISS SSTV downlink
    std::string satLrptVariant = "m2x"; // m2x: Meteor-M N2-3/N2-4 (OQPSK); m2: old N2 (QPSK)
    double satSstvBwHz = 30000.0;     // FM channel width for SSTV (Doppler included)

    // ---- Web ----
    std::string httpBind = "0.0.0.0";
    int    httpPort = 8080;
    bool   autostart = true;

    // ---- Receivers ----
    // Optional [rx NAME] sections of the config file: each one is a scanner of its
    // own that takes the base settings above and overrides some of them (device,
    // device_serial, ranges, sample_rate, gains, scan_mode, active_lists...).
    // No sections = one implicit receiver "main" using the base settings.
    struct ReceiverSpec
    {
        std::string name;
        std::map<std::string, std::string> over;
    };
    std::vector<ReceiverSpec> receivers;
    std::string receiverName = "main"; // set in the effective config of a receiver

    // Optional [export NAME] sections: scheduled archives of recordings (see export/exporter.h).
    struct ExportSpec
    {
        std::string name;
        std::map<std::string, std::string> over;
    };
    std::vector<ExportSpec> exports;
    // Optional [telegram NAME] sections: live notifications to separate chats (see notify/telegram.h).
    struct TelegramSpec
    {
        std::string name;
        std::map<std::string, std::string> over;
    };
    std::vector<TelegramSpec> telegramTargets;
    // ADS-B: aircraft.json of an external decoder (readsb, dump1090-fa, tar1090)
    bool   adsbEnabled = false;
    std::string adsbSource = "http://127.0.0.1:8080/data/aircraft.json"; // URL, or a file such as /run/readsb/aircraft.json
    double adsbLat = 0.0, adsbLon = 0.0;   // your position (0, 0 = not set): distance and bearing
    int    adsbIntervalS = 2;
    std::string exportsDir = "exports"; // where archives kept on disk go

    static bool validReceiverName(const std::string& n);
    // Keys that only make sense for the whole process.
    static bool isGlobalKey(const std::string& key);
    // Effective settings of one receiver (base + overrides). Empty name = implicit "main".
    bool forReceiver(const std::string& name, Config& out, std::string& err) const;
    std::vector<std::string> receiverNames() const; // "main" when none are defined
    // Receiver overrides as "key = value" lines and back.
    static std::string overToText(const std::map<std::string, std::string>& over);
    static std::map<std::string, std::string> overFromText(const std::string& text);

    // Serialisation.
    std::map<std::string, std::string> toMap() const;
    // Applies recognised keys; returns a human readable error for bad values.
    bool fromMap(const std::map<std::string, std::string>& kv, std::string& err);

    bool load(const std::string& path, std::string& err);
    bool save(const std::string& path) const;
};

std::string formatRanges(const std::vector<FreqRange>& r);
bool parseRanges(const std::string& s, std::vector<FreqRange>& out, std::string& err);
