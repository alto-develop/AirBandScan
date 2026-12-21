// Built-in VAD on synthetic audio.
#include "engine/vad.h"
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)
static const int kRate = 8000;

static std::vector<float> speechBurst(double sec)
{
    std::vector<float> a((size_t)(sec * kRate));
    double ph = 0;
    for (size_t i = 0; i < a.size(); ++i)
    {
        double t = (double)i / kRate;
        ph += 2 * M_PI * (140 + 30 * std::sin(2 * M_PI * 0.7 * t)) / kRate;
        double s = 0;
        for (int h = 1; h <= 12; ++h) s += std::sin(h * ph) / (h * h * 0.35 + 1);
        double env = std::max(0.0, std::sin(2 * M_PI * 3.5 * t));
        a[i] = (float)(0.3 * s * (0.3 + 0.7 * env));
    }
    return a;
}
static void addNoise(std::vector<float>& a, double amp, unsigned seed)
{
    std::mt19937 g(seed);
    std::normal_distribution<float> d(0.f, 1.f);
    for (auto& x : a) x += amp * d(g);
}

int main()
{
    std::string err;
    VadEngine* v = vadEngineFor("builtin", err);
    CHECK(v != nullptr);
    CHECK(vadEngineFor("off", err) == nullptr && err.empty());
    CHECK(vadEngineFor("onnx", err) == nullptr && !err.empty());

    // 1.5 s noise, 3 s speech, 2 s noise, 3 s speech, 1.5 s noise
    std::vector<float> a;
    auto push = [&](std::vector<float> s, bool speech) { if (!speech) addNoise(s, 0.01, (unsigned)a.size() + 1); else addNoise(s, 0.01, 5); a.insert(a.end(), s.begin(), s.end()); };
    push(std::vector<float>((size_t)(1.5 * kRate), 0.f), false);
    push(speechBurst(3), true);
    push(std::vector<float>((size_t)(2.0 * kRate), 0.f), false);
    push(speechBurst(3), true);
    push(std::vector<float>((size_t)(1.5 * kRate), 0.f), false);
    std::vector<float> carrier(a.size(), 1.0f);
    VadResult r = v->analyse(a, carrier);
    std::printf("speech: frac=%.2f lead=%d tail=%d pause=%d\n", r.speechFrac, r.leadMs, r.tailMs, r.longestPauseMs);
    CHECK(r.valid && r.engine == "builtin");
    CHECK(r.speechFrac > 0.5 && r.speechFrac < 0.8);   // 6 of 11 s
    CHECK(r.leadMs > 1200 && r.leadMs < 1700);
    CHECK(r.tailMs > 1200 && r.tailMs < 1800);
    CHECK(r.longestPauseMs > 1500 && r.longestPauseMs < 2600);
    std::printf("speech SNR %.1f dB\n", r.snrDb);
    CHECK(r.snrDb > 15 && r.snrDb < 60);   // loud speech over a 0.01 noise floor

    // white noise only: nothing stands out
    std::vector<float> n(8 * kRate, 0.f);
    addNoise(n, 0.15, 3);
    VadResult rn = v->analyse(n, std::vector<float>(n.size(), 1.0f));
    std::printf("noise : frac=%.2f\n", rn.speechFrac);
    CHECK(rn.valid && rn.speechFrac < 0.05);
    CHECK(rn.snrDb < 0);                    // no speech: no SNR

    // held tone: constant level, nothing stands out
    std::vector<float> t(10 * kRate);
    for (size_t i = 0; i < t.size(); ++i) t[i] = (float)(0.3 * std::sin(2 * M_PI * 1000.0 * i / kRate));
    VadResult rt = v->analyse(t, std::vector<float>(t.size(), 1.0f));
    std::printf("tone  : frac=%.2f\n", rt.speechFrac);
    CHECK(rt.valid && rt.speechFrac < 0.05);

    // rule_voice_needs_speech helper: a tone is "no speech at all", speech is not, an unmeasured one is not
    CHECK(noSpeechAtAll(rt, 0.0) && !noSpeechAtAll(rt, 0.3));
    VadResult none;
    CHECK(!noSpeechAtAll(none, 0.0));

    // too short
    CHECK(!v->analyse(std::vector<float>(800, 0.f), std::vector<float>(800, 1.f)).valid);
    std::printf(failures ? "FAILED\n" : "vad_test PASS\n");
    return failures ? 1 : 0;
}
