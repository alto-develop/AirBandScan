// Features of the speech classifier on synthetic audio.
#include "engine/classifier.h"
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

static const int kRate = 8000;

// Voiced "speech": a gliding 110-170 Hz pitch with harmonics up to ~1.8 kHz, 3.5 Hz syllables with pauses.
static std::vector<float> speech(double sec)
{
    std::vector<float> a((size_t)(sec * kRate));
    double ph = 0;
    for (size_t i = 0; i < a.size(); ++i)
    {
        double t = (double)i / kRate;
        double f0 = 140 + 30 * std::sin(2 * M_PI * 0.7 * t);
        ph += 2 * M_PI * f0 / kRate;
        double s = 0;
        for (int h = 1; h <= 12; ++h) s += std::sin(h * ph) / (h * h * 0.35 + 1);
        double env = std::max(0.0, std::sin(2 * M_PI * 3.5 * t));
        env = env * env * ((std::fmod(t, 1.6) < 1.2) ? 1.0 : 0.05);   // pauses
        a[i] = (float)(0.25 * s * env);
    }
    return a;
}

static std::vector<float> noise(double sec, double amp)
{
    std::mt19937 g(7);
    std::normal_distribution<float> d(0.f, 1.f);
    std::vector<float> a((size_t)(sec * kRate));
    for (auto& x : a) x = amp * d(g);
    return a;
}

static std::vector<float> tone(double sec, double hz, double amp)
{
    std::vector<float> a((size_t)(sec * kRate));
    for (size_t i = 0; i < a.size(); ++i) a[i] = (float)(amp * std::sin(2 * M_PI * hz * i / kRate));
    return a;
}

int main()
{
    const double thr = 0.5;
    auto run = [&](const std::vector<float>& a) { return classifyVoice(a, std::vector<float>(a.size(), 1.0f), thr); };

    VoiceVerdict sp = run(speech(8));
    VoiceVerdict ns = run(noise(8, 0.15));
    VoiceVerdict tn = run(tone(30, 1000, 0.3));
    std::printf("speech: voice=%d score=%.2f hf=%.2f flat=%.2f steady=%.2f\n", sp.voice, sp.score, sp.hfRatio, sp.flatness, sp.steadyFrac);
    std::printf("noise : voice=%d score=%.2f hf=%.2f flat=%.2f steady=%.2f\n", ns.voice, ns.score, ns.hfRatio, ns.flatness, ns.steadyFrac);
    std::printf("tone  : voice=%d score=%.2f hf=%.2f flat=%.2f steady=%.2f\n", tn.voice, tn.score, tn.hfRatio, tn.flatness, tn.steadyFrac);

    CHECK(sp.voice);                                  // the decision is unchanged
    CHECK(!ns.voice && !tn.voice);
    CHECK(sp.hfRatio >= 0 && sp.hfRatio < 0.15);      // speech keeps its energy low
    CHECK(ns.hfRatio > 0.30);                         // white noise: 1.5 of 4 kHz = ~38 % above 2.5 kHz
    CHECK(sp.flatness < 0.25 && ns.flatness > 0.5);   // harmonic vs noise-like
    CHECK(tn.steadyFrac > 0.9 && sp.steadyFrac < 0.6);// a held tone never changes level
    VoiceVerdict shortOne = run(std::vector<float>(100, 0.f));
    CHECK(shortOne.hfRatio < 0 && shortOne.flatness < 0);   // too short: not measured

    // ---- speech buried in broadband noise: the full-band pitch test misses it, the speech-band second opinion finds it ----
    {
        std::vector<float> sp8 = speech(6), nz = noise(6, 0.15);
        std::vector<float> noisy(sp8.size());
        for (size_t i = 0; i < noisy.size(); ++i) noisy[i] = sp8[i] + nz[i];
        std::vector<float> car(noisy.size(), 1.0f);
        VoiceVerdict plain = classifyVoice(noisy, car, thr), band = classifyVoiceSpeechBand(noisy, car, thr);
        std::printf("noisy speech: plain voice=%d score=%.2f voiced=%.2f | speech band voice=%d score=%.2f voiced=%.2f\n", plain.voice, plain.score, plain.voicedFrac, band.voice, band.score, band.voicedFrac);
        CHECK(!plain.voice && band.voice && band.score > plain.score);
        // the second opinion must not turn noise, tones, FSK data, hum or a dead carrier into speech
        std::vector<float> fsk(kRate * 6), hum(kRate * 6);
        for (size_t i = 0; i < fsk.size(); ++i)
        {
            static double ph = 0;
            ph += 2 * M_PI * (((i / 6) % 2) ? 2400.0 : 1200.0) / kRate;   // 1200 baud, 1200/2400 Hz
            fsk[i] = (float)(0.2 * std::sin(ph));
            double h = 0;
            for (int k = 1; k <= 5; ++k) h += 0.05 * std::sin(2 * M_PI * 100.0 * k * (double)i / kRate);
            hum[i] = (float)h;
        }
        auto n2 = noise(6, 0.15);
        for (const auto* sig : {&n2, &fsk, &hum})
        {
            VoiceVerdict w = classifyVoiceSpeechBand(*sig, std::vector<float>(sig->size(), 1.0f), thr);
            std::printf("  control: voice=%d score=%.2f\n", w.voice, w.score);
            CHECK(!w.voice && w.score < 0.30);
        }
        VoiceVerdict tw = classifyVoiceSpeechBand(tone(30, 1000, 0.3), std::vector<float>(30 * kRate, 1.0f), thr);
        CHECK(!tw.voice);
        // clean speech is still speech
        CHECK(classifyVoiceSpeechBand(sp8, car, thr).voice);
    }

    std::printf(failures ? "FAILED\n" : "PASS\n");
    return failures ? 1 : 0;
}
