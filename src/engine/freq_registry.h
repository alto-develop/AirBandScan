// Frequency lists: one CSV file per list in the lists directory.
//
//   freq_mhz,label,modulation,bandwidth_hz,rule
//   134.475,Warsaw Tower,am,,voice
//   131.550,ACARS,,,ignore
//
// rule: auto   - listed only (what "lists" mode records)
//       voice  - everything heard here is voice, whatever the classifier says
//       ignore - never recorded (interference, data channels)
// A frequency matches an entry within +-4 kHz: stations drift and Doppler
// shifts moving transmitters, and the 8.33 kHz raster still keeps neighbours apart.
#pragma once

#include <algorithm>
#include <map>
#include <mutex>
#include <string>
#include <vector>

constexpr double kFreqMatchHz = 4000.0;

struct FreqEntry
{
    double freqHz = 0.0;
    std::string label;
    std::string modulation;   // "", "am", "nfm", "usb", "lsb"; the frequency of an SSB entry is the dial (suppressed carrier)
    int bandwidthHz = 0;      // 0 = scanner default
    std::string rule = "auto";
    std::string list;         // file name without ".csv"
};

class FreqRegistry
{
public:
    // The lists written by the "voice" / "ignore" buttons in the web UI.
    static constexpr const char* kKnownList = "known";
    static constexpr const char* kIgnoreList = "interference";

    void setDir(const std::string& dir);
    std::string dir() const;
    // Comma separated list names; empty = every list.
    void setActive(const std::string& names);

    bool reload(std::string& err);
    // Cheap: compares file times, reloads only on a change. True if reloaded.
    bool reloadIfChanged();

    // Best entry within +-4 kHz among the active lists (nearest; on a tie
    // ignore beats voice beats auto).
    bool find(double hz, FreqEntry& out) const;
    // The same for a receiver with its own `active_lists` (comma separated names, empty = every list).
    bool find(double hz, FreqEntry& out, const std::string& activeNames) const;
    // Is hz (+-4 kHz) in one of the named lists (active or not), ignoring "ignore" entries?
    bool inLists(double hz, const std::vector<std::string>& names) const;
    std::vector<FreqEntry> entries() const;   // active lists only
    std::vector<FreqEntry> entries(const std::string& activeNames) const;   // for a receiver with its own `active_lists`

    // Web UI actions: rule = auto | voice | ignore for the frequency.
    bool setRule(double hz, const std::string& rule, const std::string& label, std::string& err);

    struct ListInfo
    {
        std::string name;
        int count = 0;
        bool active = true;
    };
    std::vector<ListInfo> lists() const;
    bool exportCsv(const std::string& name, std::string& csv) const;
    // channelNames: the frequency column holds 8.33 kHz channel names (120.705) and is converted to the real frequency.
    bool importCsv(const std::string& name, const std::string& csv, std::string& err, bool channelNames = false);
    bool removeList(const std::string& name, std::string& err);

    static bool validName(const std::string& name);
    static bool parseCsv(const std::string& text, const std::string& list,
                         std::vector<FreqEntry>& out, std::string& err, bool channelNames = false);
    // 8.33 kHz channel name (MHz, e.g. 120.705 or 120.710) -> real frequency in Hz (120.700 / 120.708333 MHz).
    // Names end in .x00 .x05 .x10 .x15 .x25 .x30 ... (the last two kHz digits within a 25 kHz block: 0 and 5 -> block start,
    // 10 -> +8.333 kHz, 15 -> +16.667 kHz). Returns false for a name that is not a channel name.
    static bool channelNameToHz(double mhz, double& hz);
    static std::string toCsv(const std::vector<FreqEntry>& v);

private:
    bool writeList(const std::string& name, const std::vector<FreqEntry>& v, std::string& err);
    bool loadLocked(std::string& err);
    std::string signatureLocked() const;
    bool isActive(const std::string& name) const;
    static bool isIn(const std::vector<std::string>& v, const std::string& name) { return v.empty() || std::find(v.begin(), v.end(), name) != v.end(); }
    bool findIn(double hz, FreqEntry& out, const std::vector<std::string>* act) const;
    std::vector<FreqEntry> entriesIn(const std::vector<std::string>* act) const;

    mutable std::mutex mtx_;
    std::string dir_ = "lists";
    std::vector<std::string> active_;
    std::map<std::string, std::vector<FreqEntry>> lists_;
    std::string signature_;
};
