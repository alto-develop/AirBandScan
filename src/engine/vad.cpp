#include "engine/vad.h"

#include <algorithm>
#include <cmath>

namespace
{
constexpr int kRate = 8000;
constexpr int kFrame = 160; // 20 ms

class BuiltinVad : public VadEngine
{
public:
    VadResult analyse(const std::vector<float>& a, const std::vector<float>& carrier) override
    {
        VadResult r;
        const int n = (int)std::min(a.size(), carrier.size());
        const int frames = n / kFrame;
        if (frames < 10) return r;

        std::vector<float> cs(carrier.begin(), carrier.begin() + n);
        std::nth_element(cs.begin(), cs.begin() + cs.size() * 7 / 10, cs.end());
        const float ref = cs[cs.size() * 7 / 10];

        std::vector<double> db(frames), dd(frames);
        std::vector<char> up(frames);
        std::vector<double> upDb;
        for (int f = 0; f < frames; ++f)
        {
            const float* x = &a[(size_t)f * kFrame];
            double e = 0, d = 0;
            for (int i = 0; i < kFrame; ++i)
            {
                e += (double)x[i] * x[i];
                if (i) d += (double)(x[i] - x[i - 1]) * (x[i] - x[i - 1]);
            }
            db[f] = 10.0 * std::log10(e / kFrame + 1e-12);
            dd[f] = e > 1e-9 ? d / e : 2.0;
            up[f] = carrier[(size_t)f * kFrame + kFrame / 2] >= 0.5f * ref;
            if (up[f]) upDb.push_back(db[f]);
        }
        if (upDb.size() < 10) return r;

        std::vector<double> s = upDb;
        std::sort(s.begin(), s.end());
        const double floorDb = s[(size_t)(0.15 * (s.size() - 1))];
        const double p90 = s[(size_t)(0.90 * (s.size() - 1))];
        // Nothing stands out of the noise: no speech (carrier, noise, steady tone).
        const bool dynamic = p90 - floorDb >= 6.0;

        std::vector<char> act(frames, 0);
        if (dynamic)
            for (int f = 0; f < frames; ++f)
                act[f] = up[f] && db[f] > floorDb + 6.0 && db[f] > -40.0 && dd[f] < 1.3;
        // bridge gaps up to 4 frames (80 ms), then drop runs shorter than 3 frames
        for (int f = 0; f < frames;)
        {
            if (act[f]) { ++f; continue; }
            int g = f;
            while (g < frames && !act[g]) ++g;
            if (f > 0 && g < frames && g - f <= 4)
                for (int k = f; k < g; ++k) act[k] = 1;
            f = g;
        }
        for (int f = 0; f < frames;)
        {
            if (!act[f]) { ++f; continue; }
            int g = f;
            while (g < frames && act[g]) ++g;
            if (g - f < 3)
                for (int k = f; k < g; ++k) act[k] = 0;
            f = g;
        }

        int first = -1, last = -1, count = 0, pause = 0, run = 0;
        for (int f = 0; f < frames; ++f)
        {
            if (act[f])
            {
                if (first < 0) first = f;
                else pause = std::max(pause, run);
                last = f;
                run = 0;
                ++count;
            }
            else
                ++run;
        }
        // Speech-to-noise: mean power of the speech frames against the mean power of the carrier-up frames
        // without speech (pauses, lead, tail). The audio is normalised by the carrier, so on AM the pauses hold
        // the noise of the channel and the ratio tells how clearly the speech stands out.
        {
            double ps = 0, pn = 0;
            int ns = 0, nn = 0;
            for (int f = 0; f < frames; ++f)
            {
                if (act[f]) { ps += std::pow(10.0, db[f] / 10.0); ++ns; }
                else if (up[f]) { pn += std::pow(10.0, db[f] / 10.0); ++nn; }
            }
            if (ns >= 5 && nn >= 5 && pn > 0 && ps > 0)
                r.snrDb = std::clamp(10.0 * std::log10((ps / ns) / (pn / nn)), 0.0, 60.0);
        }
        r.valid = true;
        r.engine = "builtin";
        r.speechFrac = (double)count / (double)upDb.size();
        if (first >= 0)
        {
            const double ms = 1000.0 * kFrame / kRate;
            r.leadMs = (int)(first * ms);
            r.tailMs = (int)((frames - 1 - last) * ms);
            r.longestPauseMs = (int)(pause * ms);
        }
        else
        {
            r.leadMs = r.tailMs = (int)((long long)frames * 1000 * kFrame / kRate);
        }
        return r;
    }
};
} // namespace

VadEngine* vadEngineFor(const std::string& name, std::string& err)
{
    static BuiltinVad builtin;
    if (name == "off") return nullptr;
    if (name == "builtin") return &builtin;
    err = "unknown vad_engine '" + name + "' (off or builtin)";
    return nullptr;
}
