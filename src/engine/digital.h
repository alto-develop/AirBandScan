// Rough classification of digital-looking signals. Nothing is decoded and no decision of the
// scanner depends on it: the result is recorded in the .meta file and shown on the Digital page.
//
// Two inputs: the shape of the signal in the scanner's spectrum when the transmission opened
// (occupied bandwidth at -6 dB and at -15 dB below the peak) and the audio features of the
// recording (high-frequency energy, spectral flatness, steadiness).
#pragma once

#include <string>
#include <vector>

struct SpectralShape
{
    double bw6Hz = -1;   // contiguous width around the peak, 6 dB below it (-1 = not measured)
    double bw15Hz = -1;  // 15 dB below it; -1 when the peak is too weak for that
    int loBin6 = -1, hiBin6 = -1;   // first/last bin of the -6 dB region (-1 = not measured)
    bool atEdge6 = false;           // the -6 dB region reaches the usable edge of the scanner window: the width is a lower bound
};

// rel = level above the noise floor per bin (dB); peak = bin of the maximum; [lo, hi] = usable bins.
// Returns an unmeasured shape when the bins are wider than 4 kHz.
SpectralShape measureShape(const std::vector<float>& rel, int peak, int lo, int hi, double binHz);

struct DigitalGuess
{
    std::string cls;   // "" (nothing special), "narrow", "12k5", "25k", "wide"
    std::string text;  // human readable, always with a question mark: it is a guess
};

DigitalGuess guessDigital(const SpectralShape& s, double steadyFrac, double flatness, double hfRatio, bool voice);

// short names of the classes for tables
const char* digitalClassTitle(const std::string& cls);
