// Human-confirmed signal types for the dataset flow (docs/DATASET_SPEC.md, stage 4).
// The scanner never assigns these: only a person does, in the web UI. A type does not change voice/ignore/keep decisions.
// Names are stable identifiers; the global YOLO class IDs live in the URH class registry and are mapped at export time.
#pragma once

#include <cstring>
#include <string>

namespace sigtypes
{
struct Type { const char* id; const char* family; const char* label; };

inline const Type* all(int& n)
{
    static const Type t[] = {
        {"wefax", "data", "WEFAX"}, {"cw", "data", "CW / Morse"}, {"usb", "voice_mode", "USB (not voice)"}, {"lsb", "voice_mode", "LSB (not voice)"},
        {"am", "voice_mode", "AM (not voice)"}, {"nfm", "voice_mode", "NFM (not voice)"}, {"psk", "data", "PSK"}, {"ft8", "data", "FT8 / FT4"},
        {"cis12", "data", "CIS-12"}, {"cis36", "data", "CIS-36"}, {"cis112", "data", "CIS-112"}, {"stanag", "data", "STANAG"},
        {"acars", "data", "ACARS"}, {"vdl2", "data", "VDL2"}, {"dmr", "data", "DMR"}, {"dpmr", "data", "dPMR"}, {"nxdn", "data", "NXDN"},
        {"other_digital", "data", "Other digital"},
        {"comb_interference", "interference", "Comb of spurs"}, {"wideband_noise", "interference", "Wideband noise"},
        {"spur_carrier", "interference", "Spur / steady carrier"}, {"tv_audio_carrier", "interference", "Analogue TV audio carrier"},
        {"switching_psu_noise", "interference", "Switching power supply noise"}, {"other_interference", "interference", "Other interference"},
        {"plain_noise", "noise", "Plain noise (negative sample)"}, {"unknown_signal", "unknown", "Unknown signal"},
    };
    n = (int)(sizeof(t) / sizeof(t[0]));
    return t;
}

inline bool validType(const std::string& id)
{
    int n;
    const Type* t = all(n);
    for (int i = 0; i < n; ++i) if (id == t[i].id) return true;
    return false;
}

inline const char* const* sources(int& n)
{
    static const char* const s[] = {"unknown", "usb_device", "hdmi_device", "switching_power_supply", "fm_transmitter", "other_radio_station", "other"};
    n = (int)(sizeof(s) / sizeof(s[0]));
    return s;
}

// Global class IDs of the URH Dataset Studio class registry (urh_rf_classes 1.0.0, active classes). Types without an ID
// (interference, other digital, noise) are exported with global_class_id = null until the registry assigns one.
inline int registryId(const std::string& id)
{
    static const char* const names[] = {"wefax", "cw", "usb", "lsb", "am", "nfm", "psk", "ft8", "cis12", "cis36", "cis112", "stanag"};
    for (int i = 0; i < 12; ++i) if (id == names[i]) return i;
    return -1;
}
inline const char* family(const std::string& id)
{
    int n;
    const Type* t = all(n);
    for (int i = 0; i < n; ++i) if (id == t[i].id) return t[i].family;
    return "";
}

inline bool validSource(const std::string& id)
{
    int n;
    const char* const* s = sources(n);
    for (int i = 0; i < n; ++i) if (id == s[i]) return true;
    return false;
}
}
