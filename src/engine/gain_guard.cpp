#include "engine/gain_guard.h"

#include <algorithm>

bool GainGuard::update(int64_t now, double jamDb, uint64_t overloads)
{
    if (!seen_)
    {
        seen_ = true;
        lastOverloads_ = overloads;
    }
    bool ovHot;
    if (c_.overloadsPerWindow <= 0) ovHot = overloads > lastOverloads_;
    else
    {
        // Short bursts come with gaps: count them over the whole hold time instead of second by second.
        const int64_t win = std::max<int64_t>(1, c_.holdS) * 1000;
        hist_.push_back({now, overloads});
        while (hist_.size() > 1 && now - hist_.front().first > win) hist_.pop_front();
        ovHot = overloads - hist_.front().second >= (uint64_t)c_.overloadsPerWindow;
    }
    const bool hot = jamDb >= c_.triggerDb || ovHot;
    lastOverloads_ = overloads;
    const int64_t hold = (int64_t)c_.holdS * 1000, recover = (int64_t)c_.recoverS * 1000 * backoff_;
    if (hot)
    {
        calmSince_ = 0;
        if (!hotSince_) hotSince_ = now;
        if (now - hotSince_ >= hold && level_ < c_.maxLevel && now - lastChange_ >= hold)
        {
            ++level_;
            lastChange_ = now;
            hotSince_ = now;
            if (lastRecover_ && now - lastRecover_ < 2 * recover) backoff_ = std::min(backoff_ * 2, 8);   // came straight back
            return true;
        }
        return false;
    }
    hotSince_ = 0;
    if (!calmSince_) calmSince_ = now;
    if (level_ > 0 && now - calmSince_ >= recover && now - lastChange_ >= recover)
    {
        --level_;
        lastChange_ = now;
        calmSince_ = now;
        lastRecover_ = now;
        return true;
    }
    if (level_ == 0 && backoff_ > 1 && now - calmSince_ >= 3 * recover) backoff_ = 1;
    return false;
}
