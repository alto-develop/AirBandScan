#include "engine/quarantine.h"

#include "util/log.h"

#include <algorithm>
#include <chrono>
#include <cmath>

static int64_t nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

void Quarantine::configure(const Config& c)
{
    std::lock_guard<std::mutex> lk(mtx_);
    on_ = c.quarantine;
    strikes_ = c.quarantineStrikes;
    minutes_ = c.quarantineMinutes;
    maxMinutes_ = std::max(c.quarantineMinutes, c.quarantineMaxMinutes);
    maxDurationS_ = c.maxDurationS;
    if (!on_) items_.clear();
}

bool Quarantine::enabled() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    return on_;
}

Quarantine::Entry* Quarantine::find(int64_t k)
{
    for (auto& [kk, e] : items_)
        if (kk == k) return &e;
    return nullptr;
}

bool Quarantine::blocked(double f)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (!on_ || items_.empty()) return false;
    const int64_t now = nowMs();
    for (int64_t k = key(f) - 1; k <= key(f) + 1; ++k) // +-1 kHz: the raster of a detection can be off by a bin
        if (Entry* e = find(k))
            if (e->untilMs > now) { ++e->skipped; return true; }
    return false;
}

bool Quarantine::isSteady(const RecordingInfo& r, double maxDurationS)
{
    if (r.voice || r.doubtful || r.keep || r.manual || r.ruleVoice) return false;
    if (r.steadyFrac >= 0.8) return true;
    return maxDurationS > 0 && r.durationMs >= maxDurationS * 1000.0 * 0.95;
}

void Quarantine::onRecording(const RecordingInfo& r, const FreqRegistry& reg)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (!on_) return;
    const int64_t k = key(r.freqHz), now = nowMs();
    Entry* e = find(k);
    if (r.voice || r.doubtful || r.keep || r.manual)
    {
        if (e && e->untilMs <= now) { e->strikes = 0; e->level = 0; }   // real traffic: start over
        return;
    }
    if (!isSteady(r, maxDurationS_)) return;
    FreqEntry fe;
    if (reg.find(r.freqHz, fe) && fe.rule == "voice") return;   // the user's rule wins
    if (!e)
    {
        items_.push_back({k, Entry{}});
        e = &items_.back().second;
        e->freqHz = std::round(r.freqHz / 1000.0) * 1000.0;
    }
    e->lastMs = now;
    if (e->untilMs > now) return;
    if (++e->strikes >= strikes_)
    {
        const int64_t minutes = std::min<int64_t>(maxMinutes_, (int64_t)minutes_ << std::min(e->level, 20));
        e->untilMs = now + minutes * 60000;
        e->strikes = 0;
        ++e->level;
        logWrite("[antijam] %.4f MHz is quiet for %lld min (%d steady non-voice recordings in a row)", r.freqHz / 1e6, (long long)minutes, strikes_);
    }
}

std::vector<Quarantine::Entry> Quarantine::list() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    std::vector<Entry> o;
    for (auto& [k, e] : items_) o.push_back(e);
    std::sort(o.begin(), o.end(), [](const Entry& a, const Entry& b) { return a.freqHz < b.freqHz; });
    return o;
}

bool Quarantine::release(double f)
{
    std::lock_guard<std::mutex> lk(mtx_);
    const size_t n = items_.size();
    items_.erase(std::remove_if(items_.begin(), items_.end(), [&](auto& p) { return std::llabs(p.first - key(f)) <= 1; }), items_.end());
    return items_.size() != n;
}

void Quarantine::clear()
{
    std::lock_guard<std::mutex> lk(mtx_);
    items_.clear();
}
