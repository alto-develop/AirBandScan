// modulation = auto / cw: band choice, parsing and the CW demodulator tone.
#include "dsp/channelizer.h"
#include "dsp/modulation.h"
#include "engine/config.h"
#include "engine/freq_registry.h"

#include <cmath>
#include <cstdio>

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

static double goertzel(const std::vector<float>& a, double f, double fs)
{
    double w = 2 * M_PI * f / fs, c = 2 * std::cos(w), s1 = 0, s2 = 0;
    for (size_t i = a.size() / 4; i < a.size(); ++i) { double s = a[i] + c * s1 - s2; s2 = s1; s1 = s; }
    return (s1 * s1 + s2 * s2 - c * s1 * s2) / a.size();
}

int main()
{
    // auto: broadcast segments AM, other HF by sideband convention, VHF unchanged
    CHECK(modulation::resolve("auto", 6.075e6) == "am");
    CHECK(modulation::resolve("auto", 5.505e6) == "lsb");   // Volmet below 10 MHz -> LSB by the rule (list entries override)
    CHECK(modulation::resolve("auto", 7.100e6) == "lsb");
    CHECK(modulation::resolve("auto", 14.192e6) == "usb");
    CHECK(modulation::resolve("auto", 13.264e6) == "usb");
    CHECK(modulation::resolve("auto", 121.5e6) == "am");
    CHECK(modulation::resolve("usb", 6.075e6) == "usb");
    CHECK(modulation::resolve("nfm", 14e6) == "nfm");
    CHECK(modulation::isSsb("cw") && modulation::isSsb("lsb") && !modulation::isSsb("am") && !modulation::isSsb("auto"));

    // parsing
    Config h; std::string e;
    CHECK(h.fromMap({{"modulation", "auto"}}, e) && h.modulation == "auto");
    CHECK(h.fromMap({{"modulation", "cw"}}, e) && h.modulation == "cw");
    CHECK(!h.fromMap({{"modulation", "ssb"}}, e));
    std::vector<FreqEntry> v; std::string err;
    CHECK(FreqRegistry::parseCsv("7.030,CW,cw\n14.2,x,auto\n", "t", v, err) && v.size() == 2 && v[0].modulation == "cw" && v[1].modulation == "auto");
    CHECK(!FreqRegistry::parseCsv("7.030,CW,morse\n", "t", v, err));

    // CW: a carrier 700 Hz above the dial sits at 0 Hz in the channel; the audio is a 700 Hz tone
    const double fs = 16000;
    std::vector<cf> iq(16000 * 3, cf(0.3f, 0.f));
    for (size_t i = 0; i < iq.size(); ++i) iq[i] += cf(0.01f * std::sin(i * 1.7f), 0.01f * std::cos(i * 2.9f)); // noise
    SsbDemod cw(fs, true, 700.0, 400.0, 1000.0), usb(fs, true);
    std::vector<float> a, c, b, d;
    cw.process(iq, a, c);
    usb.process(iq, b, d);
    const double t700 = goertzel(a, 700, 8000), t1500 = goertzel(a, 1500, 8000);
    const double u700 = goertzel(b, 700, 8000), u1500 = goertzel(b, 1500, 8000);
    std::printf("cw: 700 Hz %.4g, 1500 Hz %.4g; voice usb: 700 Hz %.4g, 1500 Hz %.4g\n", t700, t1500, u700, u1500);
    CHECK(t700 > 50 * t1500);      // CW demod puts the carrier at 700 Hz and rejects the rest
    CHECK(u1500 > 50 * u700);      // the voice demod keeps its 1500 Hz offset
    std::printf(failures ? "FAILED\n" : "modulation_test PASS\n");
    return failures ? 1 : 0;
}
