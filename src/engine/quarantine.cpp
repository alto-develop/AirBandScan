#include "engine/quarantine.h"

#include "util/log.h"

#include <algorithm>
#include <chrono>
#include <cmath>

static std::function<int64_t()> g_clock;

static int64_t nowMs()
{
    if (g_clock) return g_clock();
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

void Quarantine::setClockForTest(std::function<int64_t()> f) { g_clock = std::move(f); }

void Quarantine::configure(const Config& c)
{
    std::lock_guard<std::mutex> lk(mtx_);
    voiceGuardH_ = c.quarantineVoiceGuardH;
    exact_ = c.quarantine;
    wb_ = c.ignoreWideband;
    on_ = exact_ || wb_;
    wbRadiusHz_ = c.widebandRadiusKhz * 1000.0;
    wbMaxPeakDb_ = c.widebandMaxPeakDb;
    skirt_ = c.ignoreSkirt && c.ignoreWideband;
    skirtMergeHz_ = c.skirtMergeKhz * 1000.0;
    skirtMaxHz_ = c.skirtMaxKhz * 1000.0;
    strikes_ = c.quarantineStrikes;
    minutes_ = c.quarantineMinutes;
    maxMinutes_ = std::max(c.quarantineMinutes, c.quarantineMaxMinutes);
    quietMin_ = c.quarantineReleaseQuietMin;
    decayMin_ = c.quarantineLevelDecayMin;
    clearedTtlMin_ = c.quarantineClearedTtlMin;
    repeatCount_ = c.quarantineRepeatCount;
    repeatWindowMin_ = c.quarantineRepeatWindowMin;
    maxDurationS_ = c.maxDurationS;
    if (!exact_) items_.clear();
    if (!wb_) { zones_.clear(); seen_.clear(); }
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

bool Quarantine::blocked(double f, double relDb)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (!on_ || (items_.empty() && zones_.empty())) return false;
    const int64_t now = nowMs();
    maintain(now);
    for (int64_t k = key(f) - 1; k <= key(f) + 1; ++k) // +-1 kHz: the raster of a detection can be off by a bin
        if (Entry* e = find(k))
            if (e->untilMs > now) { ++e->skipped; e->lastSkipMs = now; return true; }
    if (wb_ && relDb <= wbMaxPeakDb_)
        for (auto& z : zones_)
            if (z.untilMs > now && std::fabs(z.freqHz - f) <= z.radiusHz) { ++z.skipped; z.lastSkipMs = now; return true; }
    return false;
}

Quarantine::Entry* Quarantine::findZone(double f)
{
    Entry* best = nullptr;
    for (auto& z : zones_)
        if (std::fabs(z.freqHz - f) <= z.radiusHz && (!best || std::fabs(z.freqHz - f) < std::fabs(best->freqHz - f))) best = &z;
    return best;
}

bool Quarantine::voiceInSpan(double lo, double hi, int64_t now) const
{
    if (voiceGuardH_ <= 0) return false;
    const int64_t span = (int64_t)voiceGuardH_ * 3600000, klo = key(lo), khi = key(hi);
    for (auto& p : voice_)
        if (p.first >= klo && p.first <= khi && now - p.second <= span) return true;
    return false;
}

// The zone around `centre` has just started a pause: absorb other paused zones close to it.
void Quarantine::mergeSkirt(double centre, int64_t now)
{
    for (bool again = true; again;)
    {
        again = false;
        Entry* a = nullptr;
        for (auto& z : zones_) if (std::fabs(z.freqHz - centre) <= z.radiusHz + 1.0 && z.untilMs > now) { a = &z; break; }
        if (!a) return;
        for (size_t i = 0; i < zones_.size(); ++i)
        {
            Entry& b = zones_[i];
            if (&b == a || b.untilMs <= now) continue;
            if (std::fabs(b.freqHz - a->freqHz) - a->radiusHz - b.radiusHz > skirtMergeHz_) continue;   // gap between the edges
            const double lo = std::min(a->freqHz - a->radiusHz, b.freqHz - b.radiusHz);
            const double hi = std::max(a->freqHz + a->radiusHz, b.freqHz + b.radiusHz);
            if ((hi - lo) / 2.0 > skirtMaxHz_ || voiceInSpan(lo, hi, now)) continue;
            a->freqHz = std::round((lo + hi) / 2.0 / 1000.0) * 1000.0;
            a->radiusHz = (hi - lo) / 2.0;
            a->level = std::max(a->level, b.level);
            a->untilMs = std::max(a->untilMs, b.untilMs);
            a->lastMs = std::max(a->lastMs, b.lastMs);
            a->skipped += b.skipped;
            a->lastSkipMs = std::max(a->lastSkipMs, b.lastSkipMs);
            centre = a->freqHz;
            zones_.erase(zones_.begin() + i);
            logWrite("[antijam] skirt: neighbouring zones merged into %.4f MHz (+-%.0f kHz)", a->freqHz / 1e6, a->radiusHz / 1e3);
            again = true;
            break;
        }
    }
}

void Quarantine::zoneStrike(double f, int weight, int64_t now)
{
    Entry* z = findZone(f);
    if (!z)
    {
        if (zones_.size() >= 200)   // drop the oldest idle one
        {
            auto it = std::min_element(zones_.begin(), zones_.end(), [](const Entry& a, const Entry& b) { return a.lastMs < b.lastMs; });
            zones_.erase(it);
        }
        Entry n;
        n.freqHz = std::round(f / 1000.0) * 1000.0;
        n.radiusHz = wbRadiusHz_;
        zones_.push_back(n);
        z = &zones_.back();
    }
    z->lastMs = now;
    if (z->untilMs > now) return;
    if (z->strikes == 0) { z->changedMs = now; z->clearedMs = 0; }
    z->strikes += weight;
    if (z->strikes >= strikes_)
    {
        if (voiceRecently(z->freqHz, 8400.0, now)) { z->strikes = 0; return; }
        const int64_t minutes = std::min<int64_t>(maxMinutes_, (int64_t)minutes_ << std::min(z->level, 20));
        z->untilMs = now + minutes * 60000;
        z->strikes = 0;
        ++z->level;
        beginPause(*z, now);
        logWrite("[antijam] weak steady signals around %.4f MHz (+-%.0f kHz): only weak detections are skipped for %lld min", z->freqHz / 1e6, z->radiusHz / 1e3, (long long)minutes);
        if (skirt_) mergeSkirt(z->freqHz, now);   // may erase zones: z is not used after this
    }
}

bool Quarantine::isGhost(const RecordingInfo& r, double maxDurationS, double maxPeakDb)
{
    if (!isSteady(r, maxDurationS)) return false;
    if (r.peakDb > maxPeakDb) return false;
    if (r.vadFrac >= 0.02) return false;                       // speech was found
    if (r.digClass == "narrow" || r.digClass == "12k5") return false;   // a narrow digital signal is not "wideband junk"
    return true;
}

bool Quarantine::isSteady(const RecordingInfo& r, double maxDurationS)
{
    if (r.voice || r.doubtful || r.keep || r.manual || r.ruleVoice) return false;
    if (r.steadyFrac >= 0.8) return true;
    return maxDurationS > 0 && r.durationMs >= maxDurationS * 1000.0 * 0.95;
}

void Quarantine::noteVoice(double f, int64_t when)
{
    std::lock_guard<std::mutex> lk(mtx_);
    const int64_t k = key(f);
    for (auto& p : voice_)
        if (p.first == k) { p.second = std::max(p.second, when); return; }
    if (voice_.size() >= 20000)   // forget the oldest half
    {
        std::sort(voice_.begin(), voice_.end(), [](auto& a, auto& b) { return a.second > b.second; });
        voice_.resize(10000);
    }
    voice_.push_back({k, when});
}

bool Quarantine::coincidenceRecent(const std::string& rx, int64_t withinMs) const
{
    std::lock_guard<std::mutex> lk(mtx_);
    auto it = coinc_.find(rx);
    return it != coinc_.end() && nowMs() - it->second <= withinMs;
}

bool Quarantine::voiceRecently(double f, double tolHz, int64_t now) const
{
    if (voiceGuardH_ <= 0) return false;
    const int64_t span = (int64_t)voiceGuardH_ * 3600000, kt = (int64_t)(tolHz / 1000.0);
    for (auto& p : voice_)
        if (std::llabs(p.first - key(f)) <= kt && now - p.second <= span) return true;
    return false;
}

void Quarantine::onRecording(const RecordingInfo& r, const FreqRegistry& reg)
{
    if (r.voice || r.doubtful || r.keep || r.manual) noteVoice(r.freqHz, nowMs());
    std::lock_guard<std::mutex> lk(mtx_);
    if (!on_) return;
    const int64_t k = key(r.freqHz), now = nowMs();
    maintain(now);
    Entry* e = find(k);
    if (r.voice || r.doubtful || r.keep || r.manual)
    {
        if (e && e->untilMs <= now) { e->strikes = 0; e->level = 0; e->clearedMs = 0; e->changedMs = now; e->repeats.clear(); }   // real traffic: start over
        for (auto& z : zones_)                                          // ...and in the same channel of a neighbourhood
            if (z.untilMs <= now && std::fabs(z.freqHz - r.freqHz) <= 8400.0) { z.strikes = 0; z.level = 0; z.clearedMs = 0; z.changedMs = now; }
        return;
    }
    FreqEntry fe;
    const bool voiceRule = reg.find(r.freqHz, fe) && fe.rule == "voice";
    if (repeatCount_ > 0 && exact_ && !voiceRule && !r.ruleVoice && r.vadFrac < 0.02)
    {
        // Short, pulsed or unsteady interference (a beeping carrier, a data burst) never counts as "steady": count how often it comes back instead.
        if (!e)
        {
            items_.push_back({k, Entry{}});
            e = &items_.back().second;
            e->freqHz = std::round(r.freqHz / 1000.0) * 1000.0;
        }
        e->lastMs = now;
        if (e->untilMs <= now)
        {
            const int64_t cut = now - (int64_t)repeatWindowMin_ * 60000;
            e->repeats.erase(std::remove_if(e->repeats.begin(), e->repeats.end(), [&](int64_t t) { return t < cut; }), e->repeats.end());
            e->repeats.push_back(now);
            if ((int)e->repeats.size() >= repeatCount_)
            {
                if (voiceRecently(r.freqHz, 1000.0, now)) e->repeats.clear();   // real traffic here lately: never silence it
                else
                {
                    e->repeats.clear();
                    pauseEntry(*e, r.freqHz, now, "repeated non-voice recordings");
                }
            }
        }
    }
    if (!isSteady(r, maxDurationS_)) return;
    if (voiceRule) return;   // the user's rule wins
    if (wb_ && isGhost(r, maxDurationS_, wbMaxPeakDb_))
    {
        // Prune, then look for a ghost that opened together with this one on the same receiver.
        seen_.erase(std::remove_if(seen_.begin(), seen_.end(), [&](const Seen& x) { return now - x.arrivedMs > 150000; }), seen_.end());
        int weight = 1;
        for (auto& x : seen_)
            if (x.rx == r.rx && std::llabs(x.startMs - r.startMs) <= 300 && std::fabs(x.freqHz - r.freqHz) >= 2000.0 && std::fabs(x.freqHz - r.freqHz) <= 200000.0)
            {
                weight = 2;
                coinc_[r.rx] = now;
                if (!x.paired) { x.paired = true; zoneStrike(x.freqHz, 1, now); }
                break;
            }
        seen_.push_back({r.startMs, now, r.rx, r.freqHz, weight == 2});
        zoneStrike(r.freqHz, weight, now);
    }
    if (!exact_) return;
    if (!e)
    {
        items_.push_back({k, Entry{}});
        e = &items_.back().second;
        e->freqHz = std::round(r.freqHz / 1000.0) * 1000.0;
    }
    e->lastMs = now;
    if (e->untilMs > now) return;
    if (e->strikes == 0) { e->changedMs = now; e->clearedMs = 0; }
    if (++e->strikes >= strikes_)
    {
        if (voiceRecently(r.freqHz, 1000.0, now))   // real traffic here lately: never silence it
        {
            e->strikes = 0;
            return;
        }
        pauseEntry(*e, r.freqHz, now, "steady non-voice recordings in a row");
    }
}

void Quarantine::pauseEntry(Entry& e, double freqHz, int64_t now, const char* why)
{
    const int64_t minutes = std::min<int64_t>(maxMinutes_, (int64_t)minutes_ << std::min(e.level, 20));
    e.untilMs = now + minutes * 60000;
    e.strikes = 0;
    ++e.level;
    beginPause(e, now);
    logWrite("[antijam] %.4f MHz is quiet for %lld min (%s)", freqHz / 1e6, (long long)minutes, why);
}

std::vector<Quarantine::Entry> Quarantine::list() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    const int64_t now = nowMs();
    std::vector<Entry> o;
    for (auto& [k, e] : items_) o.push_back(e);
    for (auto& z : zones_) o.push_back(z);
    for (auto& e : o) e.state = stateOf(e, now);
    std::sort(o.begin(), o.end(), [](const Entry& a, const Entry& b) { return a.freqHz < b.freqHz; });
    return o;
}

void Quarantine::beginPause(Entry& e, int64_t now)
{
    e.pausedMs = now;
    e.lastSkipMs = 0;
    e.changedMs = now;
    e.clearedMs = 0;
}

std::string Quarantine::stateOf(const Entry& e, int64_t now) const
{
    if (e.untilMs > now) return "PAUSED";
    if (e.strikes > 0) return "ACTIVE";
    if (e.clearedMs > 0 && now - e.clearedMs < (int64_t)clearedTtlMin_ * 60000) return "CLEARED";
    if (e.level > 0) return "WATCH";
    return "NORMAL";
}

// Lift a pause on a frequency where nothing was swallowed for `quietMin_` minutes, and forget one repeat level per `decayMin_`
// quiet minutes. The level is kept when a pause is lifted, so interference that comes back is paused longer.
void Quarantine::maintainOne(Entry& e, int64_t now)
{
    if (!e.repeats.empty())
    {
        const int64_t cut = now - (int64_t)repeatWindowMin_ * 60000;
        e.repeats.erase(std::remove_if(e.repeats.begin(), e.repeats.end(), [&](int64_t t) { return t < cut; }), e.repeats.end());
    }
    if (quietMin_ > 0 && e.untilMs > now)
    {
        const int64_t ref = std::max(e.pausedMs, e.lastSkipMs);
        if (ref > 0 && now - ref >= (int64_t)quietMin_ * 60000)
        {
            e.untilMs = now;
            e.strikes = 0;
            e.clearedMs = now;
            e.changedMs = now;
            logWrite("[antijam] %.4f MHz%s has been quiet for %d min: pause lifted (level %d kept)", e.freqHz / 1e6, e.radiusHz > 0 ? " (neighbourhood)" : "", quietMin_, e.level);
        }
    }
    if (decayMin_ > 0 && e.untilMs <= now && (e.level > 0 || e.strikes > 0))
    {
        const int64_t ref = std::max({e.untilMs, e.lastMs, e.lastSkipMs, e.decayedMs});
        if (ref > 0 && now - ref >= (int64_t)decayMin_ * 60000)
        {
            if (e.strikes > 0) e.strikes = 0;
            else --e.level;
            e.decayedMs = now;
            e.changedMs = now;
            if (e.level == 0) e.clearedMs = 0;
        }
    }
}

void Quarantine::maintain(int64_t now)
{
    if (quietMin_ <= 0 && decayMin_ <= 0) return;   // opt-in: nothing changes while both are off
    if (now - lastMaintainMs_ < 1000) return;
    lastMaintainMs_ = now;
    for (auto& [k, e] : items_) maintainOne(e, now);
    for (auto& z : zones_) maintainOne(z, now);
    const int64_t ttl = (int64_t)clearedTtlMin_ * 60000;
    auto idle = [&](const Entry& e) { return e.untilMs <= now && e.strikes == 0 && e.level == 0 && e.repeats.empty() && (e.clearedMs == 0 || now - e.clearedMs >= ttl); };
    items_.erase(std::remove_if(items_.begin(), items_.end(), [&](auto& p) { return idle(p.second); }), items_.end());
    zones_.erase(std::remove_if(zones_.begin(), zones_.end(), idle), zones_.end());
}

void Quarantine::tick()
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (on_) maintain(nowMs());
}

bool Quarantine::release(double f)
{
    std::lock_guard<std::mutex> lk(mtx_);
    const size_t n = items_.size() + zones_.size();
    zones_.erase(std::remove_if(zones_.begin(), zones_.end(), [&](const Entry& z) { return std::fabs(z.freqHz - f) <= z.radiusHz; }), zones_.end());
    items_.erase(std::remove_if(items_.begin(), items_.end(), [&](auto& p) { return std::llabs(p.first - key(f)) <= 1; }), items_.end());
    return items_.size() + zones_.size() != n;
}

void Quarantine::clear()
{
    std::lock_guard<std::mutex> lk(mtx_);
    items_.clear();
    zones_.clear();
    seen_.clear();   // the voice evidence stays
}
