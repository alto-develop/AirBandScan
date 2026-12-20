// Shape measurement and the digital class guess.
#include "engine/digital.h"

#include <cmath>
#include <cstdio>

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

// rel[] with a flat top of `top` bins at `peakDb`, shoulders falling by `slope` dB per bin
static std::vector<float> shape(int n, int centre, int top, float peakDb, float slope)
{
    std::vector<float> r(n, 0.f);
    for (int i = 0; i < n; ++i)
    {
        int d = std::abs(i - centre) - top / 2;
        r[i] = d <= 0 ? peakDb : std::max(0.f, peakDb - slope * d);
    }
    return r;
}

int main()
{
    const double bin = 2343.75;
    auto narrow = shape(200, 100, 1, 30, 12);       // one steep bin: an AM voice channel
    SpectralShape a = measureShape(narrow, 100, 5, 195, bin);
    std::printf("narrow: bw6 %.0f bw15 %.0f\n", a.bw6Hz, a.bw15Hz);
    CHECK(a.bw6Hz == bin && a.bw15Hz <= 3 * bin);

    auto dmr = shape(200, 100, 5, 30, 8);           // ~5 bins flat, shoulders
    SpectralShape d = measureShape(dmr, 100, 5, 195, bin);
    std::printf("12.5k : bw6 %.0f bw15 %.0f\n", d.bw6Hz, d.bw15Hz);
    CHECK(d.bw6Hz >= 5 * bin && d.bw6Hz <= 7 * bin);

    auto wide = shape(200, 100, 60, 25, 3);         // 60 bins = 140 kHz
    SpectralShape w = measureShape(wide, 100, 5, 195, bin);
    CHECK(w.bw6Hz > 50000);

    CHECK(measureShape(narrow, 100, 5, 195, 9000).bw6Hz < 0);     // bins too coarse
    CHECK(measureShape(shape(200, 100, 5, 6, 8), 100, 5, 195, bin).bw6Hz < 0); // peak too weak
    CHECK(measureShape(shape(200, 100, 5, 12, 8), 100, 5, 195, bin).bw15Hz < 0);

    // a window edge cuts the width
    SpectralShape e = measureShape(shape(200, 100, 60, 25, 3), 100, 90, 110, bin);
    CHECK(e.bw6Hz == 21 * bin);

    CHECK(guessDigital(w, 0.9, 0.3, 0.1, false).cls == "wide");
    CHECK(guessDigital(w, 0.9, 0.3, 0.1, true).cls.empty());                      // voice is never digital
    SpectralShape k25{20000, 30000};
    CHECK(guessDigital(k25, 0.5, 0.3, 0.1, false).cls == "25k");
    SpectralShape peaky{20000, 70000};                                             // wide skirts: not flat-topped
    CHECK(guessDigital(peaky, 0.5, 0.3, 0.1, false).cls.empty());
    SpectralShape k12{9400, 14000};
    CHECK(guessDigital(k12, 0.8, 0.3, 0.1, false).cls == "12k5");
    CHECK(guessDigital(k12, 0.3, 0.3, 0.1, false).cls.empty());                    // not steady: leave it
    SpectralShape n1{2300, 4600};
    CHECK(guessDigital(n1, 0.5, 0.6, 0.4, false).cls == "narrow");
    CHECK(guessDigital(n1, 0.5, 0.2, 0.1, false).cls.empty());
    CHECK(guessDigital(SpectralShape{}, 0.5, 0.6, 0.4, false).cls == "narrow");    // no shape: audio features only
    CHECK(std::string(digitalClassTitle("12k5")) == "12.5 kHz digital");
    std::printf(failures ? "FAILED\n" : "digital_test PASS\n");
    return failures ? 1 : 0;
}
