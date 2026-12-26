// Speech / not-speech decision for a finished AM transmission.
//
// sdr-monitor does this with a TensorFlow (YAMNet) model in Python; here it is
// a small, dependency-free feature classifier that works on the demodulated
// 8 kHz audio (already normalised to modulation index by AmDemod):
//
//   voiced fraction  - share of 20 ms frames with a clear 80-400 Hz pitch
//                      (normalised autocorrelation) and a speech-like
//                      zero-crossing rate. Carriers, noise and data tones fail.
//   level variation  - spread (dB) of frame loudness; speech has syllables
//                      and pauses, a dead carrier or a data burst is steady.
//   modulation depth - mean modulation; an unmodulated carrier is ~0.
#pragma once

#include <string>
#include <vector>

struct VoiceVerdict
{
    bool   voice = false;
    double score = 0.0;       // 0..1
    double voicedFrac = 0.0;  // 0..1
    double levelSpreadDb = 0.0;
    double modDepth = 0.0;
    // Extra features, recorded only: they do not change the decision yet.
    // -1 = could not be measured (no modulated frames).
    double hfRatio = -1.0;    // share of audio energy above 2.5 kHz (digital modes and noise are high)
    double flatness = -1.0;   // spectral flatness 0.3-3.4 kHz: 0 = tonal/harmonic, 1 = white noise
    double steadyFrac = -1.0; // share of frames within 1.5 dB of the median loudness (data/carriers ~1)
    std::string reason;       // human readable, shown on the "not decoded" page
};

// carrier: carrier amplitude per audio sample; frames where the carrier is
// down (before/after the transmission) are left out of the analysis.
VoiceVerdict classifyVoice(const std::vector<float>& audio8k, const std::vector<float>& carrier,
                           double threshold);

// Same decision, but the pitch analysis sees only the speech band (120-1100 Hz: two Butterworth biquads). Speech buried in
// broadband noise (SNR a few dB, weak AM modulation under a strong carrier) fails the full-band pitch test but is clearly
// periodic in this band, while white noise, tones, FSK and hum stay below the threshold. Used only as a second opinion for
// recordings the normal classifier called "not voice" (config voice_band_filter, per receiver, off by default).
VoiceVerdict classifyVoiceSpeechBand(const std::vector<float>& audio8k, const std::vector<float>& carrier, double threshold);
