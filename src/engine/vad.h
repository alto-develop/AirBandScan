// Voice-activity measurement of a finished recording (8 kHz demodulated audio).
//
// Built-in engine: no dependencies. A 20 ms frame counts as speech when it is
// clearly above the noise floor of the recording and its spectrum is not
// noise-like (first-difference energy ratio, a cheap high-frequency measure).
// Short gaps are bridged and isolated blips dropped.
//
// For now the result is only recorded (.meta, cards, hints); it does not change
// any voice / doubtful decision or cut the audio. The VadEngine interface lets a
// heavier engine (e.g. a neural model loaded at run time) be added later without
// the scanner depending on it.
#pragma once

#include <string>
#include <vector>

struct VadResult
{
    bool   valid = false;
    double speechFrac = -1.0; // share of carrier-up frames that carry speech
    int    leadMs = 0;        // silence before the first speech (from the start of the recording)
    int    tailMs = 0;        // silence after the last speech
    int    longestPauseMs = 0;// longest gap between speech
    double snrDb = -1.0;      // speech power against the carrier-up pauses (dB); -1 = not measurable
    std::string engine;       // "builtin"
};

// True when the VAD measured the recording and found no speech at all (and the classifier saw no voiced audio).
inline bool noSpeechAtAll(const VadResult& v, double voicedFrac) { return v.valid && v.speechFrac >= 0 && v.speechFrac < 0.02 && voicedFrac < 0.05; }

class VadEngine
{
public:
    virtual ~VadEngine() = default;
    virtual VadResult analyse(const std::vector<float>& audio8k, const std::vector<float>& carrier) = 0;
};

// engine name: "off" -> nullptr, "builtin" -> built-in; anything else -> nullptr and err is set
VadEngine* vadEngineFor(const std::string& name, std::string& err);
