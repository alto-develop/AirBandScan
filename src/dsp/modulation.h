// Modulation names and the HF "auto" choice.
#pragma once
#include <string>

namespace modulation
{
// Segments (kHz) where HF stations are AM broadcasters; everything else on HF
// (amateur, aeronautical, marine, utility) is single sideband or CW.
inline bool hfBroadcast(double khz)
{
    static const double seg[][2] = {{2300, 2495}, {3200, 3400}, {3900, 4000}, {4750, 5060}, {5900, 6200},
                                    {7200, 7450}, {9400, 9900}, {11600, 12100}, {13570, 13870},
                                    {15100, 15800}, {17480, 17900}, {18900, 19020}, {21450, 21850},
                                    {25670, 26100}};
    for (const auto& s : seg)
        if (khz >= s[0] && khz <= s[1]) return true;
    return false;
}

inline bool valid(const std::string& m)
{
    return m == "am" || m == "nfm" || m == "usb" || m == "lsb" || m == "cw" || m == "auto";
}

// "auto" -> a concrete mode for the (real, dial) frequency:
//   below 30 MHz: AM inside the broadcast segments, else LSB below 10 MHz, USB above;
//   30 MHz and up: AM (airband), as before.
// Anything else is returned unchanged.
inline std::string resolve(const std::string& m, double freqHz)
{
    if (m != "auto") return m;
    if (freqHz >= 30e6) return "am";
    if (hfBroadcast(freqHz / 1e3)) return "am";
    return freqHz < 10e6 ? "lsb" : "usb";
}

// Sideband modes: the channel is centred inside the sideband, the frequency is the dial.
inline bool isSsb(const std::string& m) { return m == "usb" || m == "lsb" || m == "cw"; }

// Audio offset of the passband from the dial frequency (Hz), signed: + above (USB/CW), - below (LSB).
inline double shiftHz(const std::string& m)
{
    return m == "usb" ? 1500.0 : m == "lsb" ? -1500.0 : m == "cw" ? 700.0 : 0.0;
}
} // namespace modulation
