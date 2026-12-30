#include "engine/freq_registry.h"
#include "dsp/modulation.h"

#include "util/log.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace {

std::string trim(const std::string& s)
{
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

std::string lower(std::string s)
{
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

// Splits one CSV line; "quoted, fields" and "" escapes are understood.
// Semicolon is accepted as separator when the line has no comma.
std::vector<std::string> splitCsv(const std::string& line)
{
    const char sep = (line.find(',') == std::string::npos && line.find(';') != std::string::npos) ? ';' : ',';
    std::vector<std::string> out;
    std::string cur;
    bool q = false;
    for (size_t i = 0; i < line.size(); ++i)
    {
        char c = line[i];
        if (q)
        {
            if (c == '"' && i + 1 < line.size() && line[i + 1] == '"') { cur += '"'; ++i; }
            else if (c == '"') q = false;
            else cur += c;
        }
        else if (c == '"') q = true;
        else if (c == sep) { out.push_back(trim(cur)); cur.clear(); }
        else cur += c;
    }
    out.push_back(trim(cur));
    return out;
}

bool toDouble(const std::string& s, double& v)
{
    if (s.empty()) return false;
    char* end = nullptr;
    v = std::strtod(s.c_str(), &end);
    return end && *end == 0 && std::isfinite(v);
}

std::string csvField(const std::string& s)
{
    if (s.find_first_of(",\"\n;") == std::string::npos) return s;
    std::string o = "\"";
    for (char c : s) { if (c == '"') o += '"'; o += (c == '\n' ? ' ' : c); }
    return o + "\"";
}

std::vector<std::string> splitNames(const std::string& s)
{
    std::vector<std::string> out;
    std::stringstream ss(s);
    std::string t;
    while (std::getline(ss, t, ','))
        if (!(t = trim(t)).empty()) out.push_back(t);
    return out;
}

bool sortedByFreq(const FreqEntry& a, const FreqEntry& b) { return a.freqHz < b.freqHz; }

} // namespace

bool FreqRegistry::validName(const std::string& n)
{
    if (n.empty() || n.size() > 40) return false;
    for (char c : n)
        if (!(std::isalnum((unsigned char)c) || c == '_' || c == '-')) return false;
    return true;
}

bool FreqRegistry::channelNameToHz(double mhz, double& hz)
{
    const long k = std::lround(mhz * 1000.0);            // kHz
    if (std::fabs(mhz * 1000.0 - k) > 0.01) return false;
    const long base = (k / 25) * 25, r = k - base;
    switch (r)
    {
        case 0: case 5: hz = base * 1000.0; return true;
        case 10: hz = base * 1000.0 + 25000.0 / 3.0; return true;
        case 15: hz = base * 1000.0 + 50000.0 / 3.0; return true;
        default: return false;
    }
}

bool FreqRegistry::parseCsv(const std::string& text, const std::string& list,
                            std::vector<FreqEntry>& out, std::string& err, bool channelNames)
{
    out.clear();
    std::istringstream in(text);
    std::string line;
    int no = 0;
    // Column positions: freq, label, modulation, bandwidth, rule. A header row
    // (names in any order) overrides the default order.
    int col[5] = {0, 1, 2, 3, 4};
    bool firstRow = true;
    bool chanCol = channelNames;   // the frequency column holds 8.33 kHz channel names
    auto at = [&](const std::vector<std::string>& f, int k) -> std::string
    { return col[k] >= 0 && col[k] < (int)f.size() ? f[col[k]] : std::string(); };
    while (std::getline(in, line))
    {
        ++no;
        if (no == 1 && line.size() >= 3 && (unsigned char)line[0] == 0xEF) line = line.substr(3); // BOM
        std::string t = trim(line);
        if (t.empty() || t[0] == '#') continue;
        auto f = splitCsv(t);
        double v = 0;
        const bool first = firstRow;
        firstRow = false;
        if (first && !toDouble(f[0], v))
        {
            // header row: map known names, ignore the rest
            int nc[5] = {-1, -1, -1, -1, -1};
            for (int i = 0; i < (int)f.size(); ++i)
            {
                std::string n = lower(trim(f[i]));
                if (n == "freq" || n == "freq_mhz" || n == "frequency" || n == "mhz") nc[0] = i;
                else if (n == "channel" || n == "channel_mhz" || n == "ch" || n == "channel_name") { nc[0] = i; chanCol = true; }
                else if (n == "label" || n == "name" || n == "description") nc[1] = i;
                else if (n == "modulation" || n == "mod") nc[2] = i;
                else if (n == "bandwidth_hz" || n == "bandwidth" || n == "bw") nc[3] = i;
                else if (n == "rule") nc[4] = i;
            }
            if (nc[0] < 0)
            {
                err = "line " + std::to_string(no) + ": header has no frequency column (freq_mhz)";
                return false;
            }
            for (int k = 0; k < 5; ++k) col[k] = nc[k];
            continue;
        }
        if (!toDouble(at(f, 0), v))
        {
            err = "line " + std::to_string(no) + ": bad frequency '" + at(f, 0) + "'";
            return false;
        }
        FreqEntry e;
        e.list = list;
        e.freqHz = v >= 1e6 ? v : v * 1e6;       // MHz, or Hz when large
        if (chanCol)
        {
            double hz = 0;
            if (!channelNameToHz(e.freqHz / 1e6, hz))
            {
                err = "line " + std::to_string(no) + ": '" + at(f, 0) + "' is not an 8.33 kHz channel name (it ends in .x00 .x05 .x10 .x15 .x25 ...)";
                return false;
            }
            e.freqHz = hz;
        }
        if (e.freqHz < 1e4 || e.freqHz > 7e9)
        {
            err = "line " + std::to_string(no) + ": frequency out of range";
            return false;
        }
        if (chanCol && trim(at(f, 1)).empty())
        {
            char nb[32];
            std::snprintf(nb, sizeof nb, "ch %.3f", v >= 1e6 ? v / 1e6 : v);
            e.label = nb;                       // keep the channel name the list was made from
        }
        if (e.label.empty()) e.label = at(f, 1);
        else if (!trim(at(f, 1)).empty()) e.label = at(f, 1);
        e.modulation = lower(trim(at(f, 2)));
        if (e.modulation == "fm") e.modulation = "nfm";
        if (e.modulation != "" && !modulation::valid(e.modulation))
        {
            err = "line " + std::to_string(no) + ": modulation must be am, nfm, usb, lsb, cw or auto";
            return false;
        }
        if (!trim(at(f, 3)).empty())
        {
            double bw = 0;
            if (!toDouble(at(f, 3), bw) || bw < 0 || bw > 50000)
            {
                err = "line " + std::to_string(no) + ": bad bandwidth";
                return false;
            }
            e.bandwidthHz = (int)bw;
        }
        if (!trim(at(f, 4)).empty()) e.rule = lower(trim(at(f, 4)));
        if (e.rule != "auto" && e.rule != "voice" && e.rule != "ignore")
        {
            err = "line " + std::to_string(no) + ": rule must be auto, voice or ignore";
            return false;
        }
        out.push_back(std::move(e));
    }
    return true;
}

std::string FreqRegistry::toCsv(const std::vector<FreqEntry>& v)
{
    std::string o = "freq_mhz,label,modulation,bandwidth_hz,rule\n";
    char b[48];
    for (auto& e : v)
    {
        std::snprintf(b, sizeof(b), "%.5f", e.freqHz / 1e6);
        o += std::string(b) + "," + csvField(e.label) + "," + e.modulation + "," +
             (e.bandwidthHz ? std::to_string(e.bandwidthHz) : "") + "," + e.rule + "\n";
    }
    return o;
}

void FreqRegistry::setDir(const std::string& dir)
{
    std::lock_guard<std::mutex> lk(mtx_);
    dir_ = dir;
    signature_ = "?";
}

std::string FreqRegistry::dir() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    return dir_;
}

void FreqRegistry::setActive(const std::string& names)
{
    std::lock_guard<std::mutex> lk(mtx_);
    active_ = splitNames(names);
}

bool FreqRegistry::isActive(const std::string& name) const
{
    return active_.empty() || std::find(active_.begin(), active_.end(), name) != active_.end();
}

std::string FreqRegistry::signatureLocked() const
{
    std::vector<std::string> parts;
    std::error_code ec;
    for (auto it = fs::directory_iterator(dir_, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
    {
        if (!it->is_regular_file() || it->path().extension() != ".csv") continue;
        std::error_code e2;
        auto t = fs::last_write_time(it->path(), e2).time_since_epoch().count();
        auto n = fs::file_size(it->path(), e2);
        parts.push_back(it->path().filename().string() + ":" + std::to_string(t) + ":" + std::to_string(n));
    }
    std::sort(parts.begin(), parts.end());
    std::string s;
    for (auto& p : parts) s += p + "|";
    return s;
}

bool FreqRegistry::loadLocked(std::string& err)
{
    std::map<std::string, std::vector<FreqEntry>> fresh;
    std::error_code ec;
    bool ok = true;
    for (auto it = fs::directory_iterator(dir_, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
    {
        if (!it->is_regular_file() || it->path().extension() != ".csv") continue;
        std::string name = it->path().stem().string();
        if (!validName(name)) continue;
        std::ifstream f(it->path(), std::ios::binary);
        std::stringstream ss;
        ss << f.rdbuf();
        std::vector<FreqEntry> v;
        std::string e;
        if (!parseCsv(ss.str(), name, v, e))
        {
            err = name + ".csv: " + e;
            logWrite("[lists] %s", err.c_str());
            ok = false;           // keep the previous version of a broken list
            auto old = lists_.find(name);
            if (old != lists_.end()) fresh[name] = old->second;
            continue;
        }
        std::sort(v.begin(), v.end(), sortedByFreq);
        fresh[name] = std::move(v);
    }
    lists_ = std::move(fresh);
    signature_ = signatureLocked();
    return ok;
}

bool FreqRegistry::reload(std::string& err)
{
    std::lock_guard<std::mutex> lk(mtx_);
    return loadLocked(err);
}

bool FreqRegistry::reloadIfChanged()
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (signatureLocked() == signature_) return false;
    std::string err;
    loadLocked(err);
    int n = 0;
    for (auto& [k, v] : lists_) n += (int)v.size();
    logWrite("[lists] reloaded: %d list(s), %d frequencies", (int)lists_.size(), n);
    return true;
}

bool FreqRegistry::find(double hz, FreqEntry& out) const
{
    std::lock_guard<std::mutex> lk(mtx_);
    return findIn(hz, out, nullptr);
}

bool FreqRegistry::find(double hz, FreqEntry& out, const std::string& activeNames) const
{
    const std::vector<std::string> act = splitNames(activeNames);
    std::lock_guard<std::mutex> lk(mtx_);
    return findIn(hz, out, &act);
}

bool FreqRegistry::findIn(double hz, FreqEntry& out, const std::vector<std::string>* act) const
{
    auto rank = [](const std::string& r) { return r == "ignore" ? 0 : r == "voice" ? 1 : 2; };
    bool found = false;
    double bestD = 0;
    for (auto& [name, v] : lists_)
    {
        // A list that is not active for this receiver still contributes its `ignore` entries: "Ignore" in the UI must
        // work on every receiver, also when it has its own `active_lists` (e.g. only `airports`).
        const bool listed = act ? isIn(*act, name) : isActive(name);
        auto lo = std::lower_bound(v.begin(), v.end(), hz - kFreqMatchHz,
                                   [](const FreqEntry& e, double x) { return e.freqHz < x; });
        for (auto it = lo; it != v.end() && it->freqHz <= hz + kFreqMatchHz; ++it)
        {
            if (!listed && it->rule != "ignore") continue;
            double d = std::fabs(it->freqHz - hz);
            if (!found || d < bestD - 1.0 || (std::fabs(d - bestD) <= 1.0 && rank(it->rule) < rank(out.rule)))
            {
                out = *it;
                bestD = d;
                found = true;
            }
        }
    }
    return found;
}

bool FreqRegistry::inLists(double hz, const std::vector<std::string>& names) const
{
    std::lock_guard<std::mutex> lk(mtx_);
    for (auto& n : names)
    {
        auto it = lists_.find(n);
        if (it == lists_.end()) continue;
        auto& v = it->second;
        auto lo = std::lower_bound(v.begin(), v.end(), hz - kFreqMatchHz,
                                   [](const FreqEntry& e, double x) { return e.freqHz < x; });
        for (; lo != v.end() && lo->freqHz <= hz + kFreqMatchHz; ++lo)
            if (lo->rule != "ignore") return true;
    }
    return false;
}

std::vector<FreqEntry> FreqRegistry::entries() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    return entriesIn(nullptr);
}

std::vector<FreqEntry> FreqRegistry::entries(const std::string& activeNames) const
{
    const std::vector<std::string> act = splitNames(activeNames);
    std::lock_guard<std::mutex> lk(mtx_);
    return entriesIn(&act);
}

std::vector<FreqEntry> FreqRegistry::entriesIn(const std::vector<std::string>* act) const
{
    std::vector<FreqEntry> out;
    for (auto& [name, v] : lists_)
        if (act ? isIn(*act, name) : isActive(name)) out.insert(out.end(), v.begin(), v.end());
    std::sort(out.begin(), out.end(), sortedByFreq);
    return out;
}

bool FreqRegistry::writeList(const std::string& name, const std::vector<FreqEntry>& v, std::string& err)
{
    std::error_code ec;
    fs::create_directories(dir_, ec);
    fs::path p = fs::path(dir_) / (name + ".csv"), tmp = fs::path(dir_) / (name + ".csv.tmp");
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) { err = "cannot write " + tmp.string(); return false; }
        f << toCsv(v);
        if (!f) { err = "cannot write " + tmp.string(); return false; }
    }
    fs::rename(tmp, p, ec);
    if (ec) { err = "cannot replace " + p.string() + ": " + ec.message(); return false; }
    return true;
}

bool FreqRegistry::setRule(double hz, const std::string& rule, const std::string& label, std::string& err)
{
    if (rule != "auto" && rule != "voice" && rule != "ignore") { err = "rule: auto, voice or ignore"; return false; }
    std::lock_guard<std::mutex> lk(mtx_);
    loadLocked(err); err.clear();
    const std::string target = rule == "voice" ? kKnownList : kIgnoreList;
    std::string keepLabel = label;   // a label survives a move between lists
    if (keepLabel.empty())
        for (const char* name : {kKnownList, kIgnoreList})
            for (auto& e : lists_[name])
                if (std::fabs(e.freqHz - hz) <= kFreqMatchHz && !e.label.empty()) { keepLabel = e.label; break; }
    for (const char* name : {kKnownList, kIgnoreList})
    {
        std::vector<FreqEntry> v = lists_[name];
        const bool mine = rule != "auto" && target == name;
        // Remove what the new rule replaces: the exact channel in its own list,
        // anything within the match window in the other default list.
        const double tol = mine ? 1000.0 : kFreqMatchHz;
        auto n0 = v.size();
        v.erase(std::remove_if(v.begin(), v.end(), [&](const FreqEntry& e) {
                    bool hit = std::fabs(e.freqHz - hz) <= tol;
                    if (hit && keepLabel.empty()) keepLabel = e.label;
                    return hit;
                }), v.end());
        if (mine)
        {
            FreqEntry e;
            e.freqHz = hz;
            e.label = keepLabel;
            e.rule = rule;
            e.list = name;
            v.push_back(e);
            std::sort(v.begin(), v.end(), sortedByFreq);
        }
        else if (v.size() == n0)
            continue;  // nothing changed, do not touch the file
        if (!writeList(name, v, err)) return false;
        lists_[name] = v;
    }
    signature_ = signatureLocked();
    return true;
}

std::vector<FreqRegistry::ListInfo> FreqRegistry::lists() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    std::vector<ListInfo> out;
    for (auto& [name, v] : lists_) out.push_back({name, (int)v.size(), isActive(name)});
    return out;
}

bool FreqRegistry::exportCsv(const std::string& name, std::string& csv) const
{
    std::lock_guard<std::mutex> lk(mtx_);
    auto it = lists_.find(name);
    if (it == lists_.end()) return false;
    csv = toCsv(it->second);
    return true;
}

bool FreqRegistry::importCsv(const std::string& name, const std::string& csv, std::string& err, bool channelNames)
{
    if (!validName(name)) { err = "list name: letters, digits, _ and - (up to 40)"; return false; }
    std::vector<FreqEntry> v;
    if (!parseCsv(csv, name, v, err, channelNames)) return false;
    std::sort(v.begin(), v.end(), sortedByFreq);
    std::lock_guard<std::mutex> lk(mtx_);
    if (!writeList(name, v, err)) return false;
    lists_[name] = v;
    signature_ = signatureLocked();
    return true;
}

bool FreqRegistry::removeList(const std::string& name, std::string& err)
{
    if (!validName(name)) { err = "bad list name"; return false; }
    std::lock_guard<std::mutex> lk(mtx_);
    std::error_code ec;
    fs::remove(fs::path(dir_) / (name + ".csv"), ec);
    if (ec) { err = ec.message(); return false; }
    lists_.erase(name);
    signature_ = signatureLocked();
    return true;
}
