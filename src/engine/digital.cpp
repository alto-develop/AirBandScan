#include "engine/digital.h"

#include <algorithm>

SpectralShape measureShape(const std::vector<float>& rel, int peak, int lo, int hi, double binHz)
{
    SpectralShape s;
    if (binHz <= 0 || binHz > 4000.0 || peak < lo || peak > hi || peak >= (int)rel.size()) return s;
    auto width = [&](double drop) {
        const float thr = rel[peak] - (float)drop;
        int a = peak, b = peak;
        while (a - 1 >= lo && rel[a - 1] >= thr) --a;
        while (b + 1 <= hi && rel[b + 1] >= thr) ++b;
        return (b - a + 1) * binHz;
    };
    if (rel[peak] >= 8.0f)
    {
        s.bw6Hz = width(6.0);
        const float thr = rel[peak] - 6.0f;
        int a = peak, b = peak;
        while (a - 1 >= lo && rel[a - 1] >= thr) --a;
        while (b + 1 <= hi && rel[b + 1] >= thr) ++b;
        s.loBin6 = a; s.hiBin6 = b;
        s.atEdge6 = a == lo || b == hi;
    }
    if (rel[peak] >= 18.0f) s.bw15Hz = width(15.0);
    return s;
}

DigitalGuess guessDigital(const SpectralShape& s, double steady, double flat, double hf, bool voice)
{
    DigitalGuess g;
    if (voice) return g;   // a recording judged to be voice is not reported as digital
    const double bw = s.bw6Hz;
    // flat-topped: the -15 dB width is not much larger than the -6 dB width
    const bool flatTop = s.bw15Hz < 0 || bw <= 0 || s.bw15Hz <= 2.2 * bw;
    if (bw >= 50000.0)
    {
        g.cls = "wide";
        g.text = "wideband signal (LoRa / spread spectrum / video / broadcast?)";
    }
    else if (bw >= 18000.0 && flatTop)
    {
        g.cls = "25k";
        g.text = "about 25 kHz digital (VDL2 / TETRA / P25 phase 2?)";
    }
    else if (bw >= 7000.0 && flatTop && steady >= 0.6)
    {
        g.cls = "12k5";
        g.text = "about 12.5 kHz digital (DMR / NXDN / P25?)";
    }
    else if (hf > 0.30 && flat > 0.45)
    {
        g.cls = "narrow";
        g.text = "narrow data signal (FSK / PSK / modem?)";
    }
    return g;
}

const char* digitalClassTitle(const std::string& cls)
{
    if (cls == "wide") return "Wideband";
    if (cls == "25k") return "25 kHz digital";
    if (cls == "12k5") return "12.5 kHz digital";
    if (cls == "narrow") return "Narrow data";
    return "";
}
