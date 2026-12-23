// Automatic gain reduction under jamming (anti-jam step 2b).
//
// Pure decision logic, no device access: once a second the scanner tells it how high the noise shelf is and how many
// overload events the device has reported. When that stays "hot" for `holdS` the reduction level goes up by one; when
// it has been calm for the recovery time the level goes down by one. If the trouble comes straight back after a
// recovery, the recovery time doubles (up to 8 times), so the gain does not flap.
#pragma once

#include <cstdint>
#include <deque>
#include <utility>

struct GainGuardCfg
{
    double triggerDb = 10;   // shelf (dB above the learned floor) that counts as "hot"
    int holdS = 60;          // hot this long before the next step down
    int recoverS = 900;      // calm this long before one step back
    int overloadsPerWindow = 20; // that many device overload events within `holdS` count as "hot"; 0 = any new event does
    int maxLevel = 4;        // the scanner decides what a level means (dB of gain, LNA state ...)
};

class GainGuard
{
public:
    void configure(const GainGuardCfg& c) { c_ = c; if (level_ > c_.maxLevel) level_ = c_.maxLevel; }
    // Returns true when the level changed.
    bool update(int64_t nowMs, double jamDb, uint64_t overloads);
    int level() const { return level_; }
    int backoff() const { return backoff_; }
    void reset() { *this = GainGuard(); }

private:
    GainGuardCfg c_;
    int level_ = 0, backoff_ = 1;
    int64_t hotSince_ = 0, calmSince_ = 0, lastChange_ = 0, lastRecover_ = 0;
    uint64_t lastOverloads_ = 0;
    std::deque<std::pair<int64_t, uint64_t>> hist_;   // (time, overload counter) over the last holdS
    bool seen_ = false;
};
