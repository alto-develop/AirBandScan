#include "engine/config.h"
#include "dsp/modulation.h"

#include "sdr/rtl_tcp_source.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace {

std::string trim(const std::string& s)
{
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::string num(double v, int prec = 6)
{
    char b[64];
    std::snprintf(b, sizeof(b), "%.*f", prec, v);
    // Strip trailing zeros for readability ("118.000000" -> "118").
    std::string s(b);
    if (s.find('.') != std::string::npos)
    {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    return s;
}

bool toDouble(const std::string& s, double& out)
{
    char* end = nullptr;
    std::string t = trim(s);
    if (t.empty()) return false;
    out = std::strtod(t.c_str(), &end);
    return end && *end == 0 && std::isfinite(out);
}

bool toBool(const std::string& s)
{
    std::string t = trim(s);
    return t == "1" || t == "true" || t == "on" || t == "yes";
}

} // namespace

// "118-121.5, 131.550" (MHz). A single value means that channel +-2 kHz.
bool parseRanges(const std::string& s, std::vector<FreqRange>& out, std::string& err)
{
    out.clear();
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, ','))
    {
        item = trim(item);
        if (item.empty()) continue;
        size_t dash = item.find('-', 1);
        double a = 0, b = 0;
        if (dash == std::string::npos)
        {
            if (!toDouble(item, a)) { err = "bad frequency: " + item; return false; }
            out.push_back({a * 1e6 - 2000.0, a * 1e6 + 2000.0});
        }
        else
        {
            if (!toDouble(item.substr(0, dash), a) || !toDouble(item.substr(dash + 1), b))
            {
                err = "bad range: " + item;
                return false;
            }
            if (b < a) std::swap(a, b);
            out.push_back({a * 1e6, b * 1e6});
        }
    }
    return true;
}

std::string formatRanges(const std::vector<FreqRange>& r)
{
    std::string s;
    for (auto& x : r)
    {
        if (!s.empty()) s += ", ";
        double w = x.hi - x.lo;
        if (std::fabs(w - 4000.0) < 1.0) // single channel form
            s += num((x.lo + 2000.0) / 1e6, 4);
        else
            s += num(x.lo / 1e6, 4) + "-" + num(x.hi / 1e6, 4);
    }
    return s;
}

std::map<std::string, std::string> Config::toMap() const
{
    std::map<std::string, std::string> m;
    m["device"] = device;
    m["device_index"] = std::to_string(deviceIndex);
    m["device_serial"] = deviceSerial;
    m["sample_rate"] = num(sampleRate, 0);
    m["gain_db"] = num(gainDb, 1);
    m["sdrplay_ifgr"] = std::to_string(sdrplayIfgr);
    m["sdrplay_lna_state"] = std::to_string(sdrplayLna);
    m["ppm"] = num(ppm, 1);
    m["bias_tee"] = biasTee ? "1" : "0";
    m["wav_path"] = wavPath;
    m["pluto_uri"] = plutoUri;
    m["rtltcp_address"] = rtlTcpAddress;
    m["wav_center_mhz"] = num(wavCenterHz / 1e6);
    m["ranges"] = formatRanges(ranges);
    m["ignored"] = formatRanges(ignored);
    m["channel_step_khz"] = num(channelStepHz / 1000.0, 6);
    m["modulation"] = modulation;
    m["channel_bw_khz"] = num(channelBwHz / 1000.0, 2);
    m["start_level_db"] = num(startLevelDb, 1);
    m["stop_level_db"] = num(stopLevelDb, 1);
    m["dwell_ms"] = std::to_string(dwellMs);
    m["timeout_ms"] = std::to_string(timeoutMs);
    m["min_duration_ms"] = std::to_string(minDurationMs);
    m["max_duration_s"] = std::to_string(maxDurationS);
    m["preroll_ms"] = std::to_string(prerollMs);
    m["noise_learn_ms"] = std::to_string(noiseLearnMs);
    m["voice_threshold"] = num(voiceThreshold, 2);
    m["doubtful_threshold"] = num(doubtfulThreshold, 2);
    m["vad_engine"] = vadEngine;
    m["converter_mhz"] = num(converterHz / 1e6, 4);
    m["scan_mode"] = scanMode;
    m["active_lists"] = activeLists;
    m["lists_dir"] = listsDir;
    m["recordings_dir"] = recordingsDir;
    m["mp3_auto"] = mp3Auto ? "1" : "0";
    m["mp3_bitrate"] = std::to_string(mp3Bitrate);
    m["keep_other"] = keepOther ? "1" : "0";
    m["icecast_enabled"] = icecastEnabled ? "1" : "0";
    m["icecast_host"] = icecastHost;
    m["icecast_port"] = std::to_string(icecastPort);
    m["icecast_mount"] = icecastMount;
    m["icecast_user"] = icecastUser;
    m["icecast_password"] = icecastPassword;
    m["icecast_name"] = icecastName;
    m["icecast_bitrate"] = std::to_string(icecastBitrate);
    m["icecast_mode"] = icecastMode;
    m["icecast_lists"] = icecastLists;
    m["telegram_enabled"] = telegramEnabled ? "1" : "0";
    m["telegram_token"] = telegramToken;
    m["telegram_chat"] = telegramChat;
    m["telegram_filter"] = telegramFilter;
    m["telegram_lists"] = telegramLists;
    m["telegram_min_score"] = num(telegramMinScore, 2);
    m["telegram_min_duration_s"] = num(telegramMinDurationS, 1);
    m["telegram_per_min"] = std::to_string(telegramPerMin);
    m["telegram_image"] = telegramImage ? "1" : "0";
    m["telegram_api_url"] = telegramApiUrl;
    m["telegram_proxy"] = telegramProxy;
    m["exports_dir"] = exportsDir;
    m["adsb_enabled"] = adsbEnabled ? "1" : "0";
    m["adsb_source"] = adsbSource;
    m["adsb_lat"] = num(adsbLat, 5);
    m["adsb_lon"] = num(adsbLon, 5);
    m["adsb_interval_s"] = std::to_string(adsbIntervalS);
    m["wav_policy"] = wavPolicy;
    m["wav_days"] = std::to_string(wavDays);
    m["center_avoid_khz"] = num(centerAvoidKhz, 0);
    m["antijam_adapt"] = antijamAdapt ? "1" : "0";
    m["antijam_max_db"] = num(antijamMaxDb, 1);
    m["antijam_gain"] = antijamGain ? "1" : "0";
    m["antijam_gain_trigger_db"] = num(antijamGainTriggerDb, 1);
    m["antijam_gain_floor_db"] = num(antijamGainFloorDb, 1);
    m["antijam_gain_step_db"] = num(antijamGainStepDb, 1);
    m["antijam_gain_overloads"] = std::to_string(antijamGainOverloads);
    m["quarantine_voice_guard_h"] = std::to_string(quarantineVoiceGuardH);
    m["antijam_gain_hold_s"] = std::to_string(antijamGainHoldS);
    m["antijam_gain_recover_s"] = std::to_string(antijamGainRecoverS);
    m["antijam_lna_max"] = std::to_string(antijamLnaMax);
    m["quarantine"] = quarantine ? "1" : "0";
    m["quarantine_strikes"] = std::to_string(quarantineStrikes);
    m["quarantine_minutes"] = std::to_string(quarantineMinutes);
    m["quarantine_max_minutes"] = std::to_string(quarantineMaxMinutes);
    m["quarantine_release_quiet_min"] = std::to_string(quarantineReleaseQuietMin);
    m["quarantine_level_decay_min"] = std::to_string(quarantineLevelDecayMin);
    m["quarantine_cleared_ttl_min"] = std::to_string(quarantineClearedTtlMin);
    m["sensor_id"] = sensorId;
    m["antenna"] = antenna;
    m["filter"] = filter;
    m["site"] = site;
    m["independence_group"] = independenceGroup;
    m["hardware_profile"] = hardwareProfile;
    m["hub_enabled"] = hubEnabled ? "1" : "0";
    m["hub_url"] = hubUrl;
    m["hub_token"] = hubToken;
    m["hub_interval_s"] = std::to_string(hubIntervalS);
    m["lists_in_ranges"] = listsInRanges ? "1" : "0";
    m["ignore_wideband"] = ignoreWideband ? "1" : "0";
    m["wideband_radius_khz"] = num(widebandRadiusKhz, 0);
    m["wideband_max_peak_db"] = num(widebandMaxPeakDb, 1);
    m["dataset_capture"] = datasetCapture ? "1" : "0";
    m["dataset_clip_s"] = num(datasetClipS, 1);
    m["dataset_window_khz"] = num(datasetWindowKhz, 1);
    m["dataset_nonvoice_ranges"] = formatRanges(datasetNonvoice);
    m["dataset_dir"] = datasetDir;
    m["dataset_quarantine_mb"] = num(datasetQuarantineMb, 0);
    m["dataset_quarantine_days"] = std::to_string(datasetQuarantineDays);
    m["dataset_max_per_freq"] = std::to_string(datasetMaxPerFreq);
    m["dataset_bench"] = datasetBench ? "1" : "0";
    m["ignore_skirt"] = ignoreSkirt ? "1" : "0";
    m["skirt_merge_khz"] = num(skirtMergeKhz, 0);
    m["skirt_max_khz"] = num(skirtMaxKhz, 0);
    m["voice_band_filter"] = voiceBandFilter ? "1" : "0";
    m["rule_voice_needs_speech"] = ruleVoiceNeedsSpeech ? "1" : "0";
    m["retention_days"] = std::to_string(retentionDays);
    m["max_storage_gb"] = num(maxStorageGb, 3);
    m["max_other_count"] = std::to_string(maxOtherCount);
    m["max_other_gb"] = num(maxOtherGb, 3);
    m["quarantine_repeat_count"] = std::to_string(quarantineRepeatCount);
    m["quarantine_repeat_window_min"] = std::to_string(quarantineRepeatWindowMin);
    m["run_mode"] = runMode;
    m["sat_mode"] = satMode;
    m["sat_freq_mhz"] = num(satFreqHz / 1e6, 6);
    m["sat_lrpt_variant"] = satLrptVariant;
    m["sat_sstv_bw_khz"] = num(satSstvBwHz / 1000.0, 1);
    m["http_bind"] = httpBind;
    m["http_port"] = std::to_string(httpPort);
    m["autostart"] = autostart ? "1" : "0";
    return m;
}

bool Config::fromMap(const std::map<std::string, std::string>& kv, std::string& err)
{
    Config c = *this; // validate into a copy, commit only on success
    for (auto& [key, raw] : kv)
    {
        std::string v = trim(raw);
        double d = 0;
        auto needNum = [&](double lo, double hi) -> bool {
            if (!toDouble(v, d) || d < lo || d > hi)
            {
                err = key + ": expected a number between " + num(lo) + " and " + num(hi);
                return false;
            }
            return true;
        };

        if (key == "device")
        {
            if (v != "rtlsdr" && v != "rtltcp" && v != "airspy" && v != "airspyhf" && v != "sdrplay" && v != "hackrf" && v != "pluto" && v != "wav"
#if defined(AIRBANDSCAN_SIM)
                && v != "sim"
#endif
            )
            {
                err = "device: unknown type " + v;
                return false;
            }
            c.device = v;
        }
        else if (key == "device_index") { if (!needNum(0, 64)) return false; c.deviceIndex = (int)d; }
        else if (key == "device_serial") c.deviceSerial = v;
        else if (key == "sample_rate") { if (!needNum(2.0e5, 2.0e7)) return false; c.sampleRate = d; }
        else if (key == "sdrplay_ifgr") { if (!needNum(-1, 59)) return false; c.sdrplayIfgr = (int)d; }
        else if (key == "sdrplay_lna_state") { if (!needNum(-1, 9)) return false; c.sdrplayLna = (int)d; }
        else if (key == "gain_db") { if (!needNum(-1, 100)) return false; c.gainDb = d; }
        else if (key == "ppm") { if (!needNum(-200, 200)) return false; c.ppm = d; }
        else if (key == "bias_tee") c.biasTee = toBool(v);
        else if (key == "wav_path") c.wavPath = v;
        else if (key == "rtltcp_address")
        {
            std::string h;
            int port = 0;
            if (!RtlTcpSource::parseAddress(v, h, port))
            {
                err = "rtltcp_address: expected host:port, e.g. 192.168.1.20:1234";
                return false;
            }
            c.rtlTcpAddress = v;
        }
        else if (key == "pluto_uri")
        {
            if (v.size() > 200 || v.find_first_of(" \t\r\n") != std::string::npos)
            {
                err = "pluto_uri: expected an address such as ip:192.168.2.1";
                return false;
            }
            c.plutoUri = v;
        }
        else if (key == "wav_center_mhz") { if (!needNum(0.01, 7000)) return false; c.wavCenterHz = d * 1e6; }
        else if (key == "ranges")
        {
            if (!parseRanges(v, c.ranges, err)) return false;
            if (c.ranges.empty()) { err = "ranges: at least one range is required"; return false; }
        }
        else if (key == "ignored") { if (!parseRanges(v, c.ignored, err)) return false; }
        else if (key == "channel_step_khz")
        {
            if (!needNum(0, 100)) return false;
            // "8.33" / "8.333" mean the exact 25/3 kHz airband raster.
            c.channelStepHz = std::fabs(d - 25.0 / 3.0) < 0.01 ? 25000.0 / 3.0 : d * 1000.0;
        }
        else if (key == "modulation")
        {
            std::string m = v == "fm" ? "nfm" : v;
            if (!modulation::valid(m))
            {
                err = "modulation: expected am, nfm, usb, lsb, cw or auto";
                return false;
            }
            c.modulation = m;
        }
        else if (key == "channel_bw_khz") { if (!needNum(3, 25)) return false; c.channelBwHz = d * 1000.0; }
        else if (key == "start_level_db") { if (!needNum(1, 60)) return false; c.startLevelDb = d; }
        else if (key == "stop_level_db") { if (!needNum(0.5, 60)) return false; c.stopLevelDb = d; }
        else if (key == "dwell_ms") { if (!needNum(100, 60000)) return false; c.dwellMs = (int)d; }
        else if (key == "timeout_ms") { if (!needNum(200, 30000)) return false; c.timeoutMs = (int)d; }
        else if (key == "min_duration_ms") { if (!needNum(0, 60000)) return false; c.minDurationMs = (int)d; }
        else if (key == "max_duration_s") { if (!needNum(5, 3600)) return false; c.maxDurationS = (int)d; }
        else if (key == "preroll_ms") { if (!needNum(0, 2000)) return false; c.prerollMs = (int)d; }
        else if (key == "noise_learn_ms") { if (!needNum(200, 30000)) return false; c.noiseLearnMs = (int)d; }
        else if (key == "voice_threshold") { if (!needNum(0, 1)) return false; c.voiceThreshold = d; }
        else if (key == "doubtful_threshold") { if (!needNum(0, 1)) return false; c.doubtfulThreshold = d; }
        else if (key == "converter_mhz") { if (!needNum(-30000, 30000)) return false; c.converterHz = d * 1e6; }
        else if (key == "vad_engine")
        {
            if (v != "off" && v != "builtin") { err = "vad_engine: expected off or builtin"; return false; }
            c.vadEngine = v;
        }
        else if (key == "scan_mode")
        {
            if (v != "search" && v != "lists" && v != "new") { err = "scan_mode: expected search, lists or new"; return false; }
            c.scanMode = v;
        }
        else if (key == "active_lists") c.activeLists = v;
        else if (key == "lists_dir") { if (v.empty()) { err = "lists_dir: empty"; return false; } c.listsDir = v; }
        else if (key == "recordings_dir") { if (v.empty()) { err = "recordings_dir: empty"; return false; } c.recordingsDir = v; }
        else if (key == "mp3_auto") c.mp3Auto = toBool(v);
        else if (key == "mp3_bitrate") { if (!needNum(8, 64)) return false; c.mp3Bitrate = (int)d; }
        else if (key == "keep_other") c.keepOther = toBool(v);
        else if (key == "icecast_enabled") c.icecastEnabled = toBool(v);
        else if (key == "icecast_host") c.icecastHost = v;
        else if (key == "icecast_port") { if (!needNum(1, 65535)) return false; c.icecastPort = (int)d; }
        else if (key == "icecast_mount")
        {
            if (v.empty() || v[0] != '/' || v.find_first_of(" \r\n\t") != std::string::npos) { err = "icecast_mount: must start with / and have no spaces"; return false; }
            c.icecastMount = v;
        }
        else if (key == "icecast_user") c.icecastUser = v;
        else if (key == "icecast_password") c.icecastPassword = v;
        else if (key == "icecast_name") c.icecastName = v;
        else if (key == "icecast_bitrate") { if (!needNum(16, 128)) return false; c.icecastBitrate = (int)d; }
        else if (key == "icecast_mode")
        {
            if (v != "mixed" && v != "per_receiver") { err = "icecast_mode: expected mixed or per_receiver"; return false; }
            c.icecastMode = v;
        }
        else if (key == "icecast_lists") c.icecastLists = v;
        else if (key == "telegram_enabled") c.telegramEnabled = toBool(v);
        else if (key == "telegram_token") c.telegramToken = v;
        else if (key == "telegram_chat") c.telegramChat = v;
        else if (key == "telegram_filter")
        {
            if (v != "voice" && v != "voice+review" && v != "all") { err = "telegram_filter: expected voice, voice+review or all"; return false; }
            c.telegramFilter = v;
        }
        else if (key == "telegram_lists") c.telegramLists = v;
        else if (key == "telegram_min_score") { if (!needNum(0, 1)) return false; c.telegramMinScore = d; }
        else if (key == "telegram_min_duration_s") { if (!needNum(0, 600)) return false; c.telegramMinDurationS = d; }
        else if (key == "telegram_per_min") { if (!needNum(1, 60)) return false; c.telegramPerMin = (int)d; }
        else if (key == "telegram_image") c.telegramImage = toBool(v);
        else if (key == "telegram_api_url")
        {
            if (v.rfind("http://", 0) != 0 && v.rfind("https://", 0) != 0) { err = "telegram_api_url: must start with http:// or https://"; return false; }
            c.telegramApiUrl = v;
        }
        else if (key == "telegram_proxy")
        {
            if (!v.empty() && v.rfind("http://", 0) != 0 && v.rfind("https://", 0) != 0 && v.rfind("socks5://", 0) != 0 && v.rfind("socks5h://", 0) != 0)
            { err = "telegram_proxy: must start with http://, https://, socks5:// or socks5h://"; return false; }
            c.telegramProxy = v;
        }
        else if (key == "adsb_enabled") c.adsbEnabled = toBool(v);
        else if (key == "adsb_source")
        {
            if (v.empty() || (v.find("://") != std::string::npos && v.rfind("http://", 0) != 0)) { err = "adsb_source: a file path or an http:// URL"; return false; }
            c.adsbSource = v;
        }
        else if (key == "adsb_lat") { if (!needNum(-90, 90)) return false; c.adsbLat = d; }
        else if (key == "adsb_lon") { if (!needNum(-180, 180)) return false; c.adsbLon = d; }
        else if (key == "adsb_interval_s") { if (!needNum(1, 60)) return false; c.adsbIntervalS = (int)d; }
        else if (key == "exports_dir") { if (v.empty()) { err = "exports_dir must not be empty"; return false; } c.exportsDir = v; }
        else if (key == "wav_policy")
        {
            if (v != "keep" && v != "mp3_only") { err = "wav_policy: expected keep or mp3_only"; return false; }
            c.wavPolicy = v;
        }
        else if (key == "center_avoid_khz") { if (!needNum(0, 500)) return false; c.centerAvoidKhz = d; }
        else if (key == "antijam_adapt") c.antijamAdapt = toBool(v);
        else if (key == "antijam_max_db") { if (!needNum(3, 40)) return false; c.antijamMaxDb = d; }
        else if (key == "antijam_gain") c.antijamGain = toBool(v);
        else if (key == "antijam_gain_trigger_db") { if (!needNum(3, 40)) return false; c.antijamGainTriggerDb = d; }
        else if (key == "antijam_gain_floor_db") { if (!needNum(1, 40)) return false; c.antijamGainFloorDb = d; }
        else if (key == "antijam_gain_step_db") { if (!needNum(1, 10)) return false; c.antijamGainStepDb = d; }
        else if (key == "antijam_gain_overloads") { if (!needNum(0, 100000)) return false; c.antijamGainOverloads = (int)d; }
        else if (key == "quarantine_voice_guard_h") { if (!needNum(0, 168)) return false; c.quarantineVoiceGuardH = (int)d; }
        else if (key == "antijam_gain_hold_s") { if (!needNum(5, 3600)) return false; c.antijamGainHoldS = (int)d; }
        else if (key == "antijam_gain_recover_s") { if (!needNum(30, 86400)) return false; c.antijamGainRecoverS = (int)d; }
        else if (key == "antijam_lna_max") { if (!needNum(0, 9)) return false; c.antijamLnaMax = (int)d; }
        else if (key == "quarantine") c.quarantine = toBool(v);
        else if (key == "quarantine_strikes") { if (!needNum(2, 50)) return false; c.quarantineStrikes = (int)d; }
        else if (key == "quarantine_minutes") { if (!needNum(1, 1440)) return false; c.quarantineMinutes = (int)d; }
        else if (key == "quarantine_max_minutes") { if (!needNum(1, 10080)) return false; c.quarantineMaxMinutes = (int)d; }
        else if (key == "quarantine_release_quiet_min") { if (!needNum(0, 1440)) return false; c.quarantineReleaseQuietMin = (int)d; }
        else if (key == "quarantine_level_decay_min") { if (!needNum(0, 10080)) return false; c.quarantineLevelDecayMin = (int)d; }
        else if (key == "quarantine_cleared_ttl_min") { if (!needNum(1, 1440)) return false; c.quarantineClearedTtlMin = (int)d; }
        else if (key == "ignore_wideband") c.ignoreWideband = toBool(v);
        else if (key == "lists_in_ranges") c.listsInRanges = toBool(v);
        else if (key == "sensor_id")
        {
            bool ok = v.size() <= 64;
            for (char ch : v) ok = ok && ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-');
            if (!ok) { err = "sensor_id: lower-case letters, digits, _ and - only (at most 64), e.g. abs_node01_hf_rsp1"; return false; }
            c.sensorId = v;
        }
        else if (key == "hub_enabled") c.hubEnabled = toBool(v);
        else if (key == "hub_token") c.hubToken = v;
        else if (key == "hub_interval_s") { if (!needNum(5, 300)) return false; c.hubIntervalS = (int)d; }
        else if (key == "hub_url")
        {
            if (!v.empty() && ((v.rfind("http://", 0) != 0 && v.rfind("https://", 0) != 0) || v.size() > 200 || v.find_first_of(" \t\r\n\"") != std::string::npos))
            {
                err = "hub_url: expected an address such as http://192.168.1.10:8084";
                return false;
            }
            c.hubUrl = v;
        }
        else if (key == "independence_group" || key == "hardware_profile")
        {
            bool ok = v.size() <= 64;
            for (char ch : v) ok = ok && ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-' || ch == '.');
            if (!ok) { err = key + ": letters, digits, _ - . only (at most 64)"; return false; }
            (key == "independence_group" ? c.independenceGroup : c.hardwareProfile) = v;
        }
        else if (key == "antenna" || key == "filter" || key == "site")
        {
            if (v.size() > 80) { err = key + ": at most 80 characters"; return false; }
            (key == "antenna" ? c.antenna : key == "filter" ? c.filter : c.site) = v;
        }
        else if (key == "wideband_radius_khz") { if (!needNum(5, 100)) return false; c.widebandRadiusKhz = d; }
        else if (key == "dataset_capture") c.datasetCapture = toBool(v);
        else if (key == "dataset_clip_s") { if (!needNum(1, 10)) return false; c.datasetClipS = d; }
        else if (key == "dataset_window_khz") { if (!needNum(10, 150)) return false; c.datasetWindowKhz = d; }
        else if (key == "dataset_nonvoice_ranges") { if (!parseRanges(v, c.datasetNonvoice, err)) return false; }
        else if (key == "dataset_dir") { if (v.empty() || v.size() > 200) { err = "dataset_dir: empty or too long"; return false; } c.datasetDir = v; }
        else if (key == "dataset_quarantine_mb") { if (!needNum(50, 1000000)) return false; c.datasetQuarantineMb = d; }
        else if (key == "dataset_max_per_freq") { if (!needNum(0, 1000)) return false; c.datasetMaxPerFreq = (int)d; }
        else if (key == "dataset_quarantine_days") { if (!needNum(1, 365)) return false; c.datasetQuarantineDays = (int)d; }
        else if (key == "dataset_bench") c.datasetBench = toBool(v);
        else if (key == "ignore_skirt") c.ignoreSkirt = toBool(v);
        else if (key == "skirt_merge_khz") { if (!needNum(25, 300)) return false; c.skirtMergeKhz = d; }
        else if (key == "skirt_max_khz") { if (!needNum(50, 500)) return false; c.skirtMaxKhz = d; }
        else if (key == "wideband_max_peak_db") { if (!needNum(3, 30)) return false; c.widebandMaxPeakDb = d; }
        else if (key == "voice_band_filter") c.voiceBandFilter = toBool(v);
        else if (key == "rule_voice_needs_speech") c.ruleVoiceNeedsSpeech = toBool(v);
        else if (key == "wav_days") { if (!needNum(0, 3650)) return false; c.wavDays = (int)d; }
        else if (key == "retention_days") { if (!needNum(0, 3650)) return false; c.retentionDays = (int)d; }
        else if (key == "max_storage_gb") { if (!needNum(0, 1000000)) return false; c.maxStorageGb = d; }
        else if (key == "max_other_count") { if (!needNum(0, 10000000)) return false; c.maxOtherCount = (int)d; }
        else if (key == "max_other_gb") { if (!needNum(0, 1000000)) return false; c.maxOtherGb = d; }
        else if (key == "quarantine_repeat_count") { if (!needNum(0, 1000)) return false; c.quarantineRepeatCount = (int)d; }
        else if (key == "quarantine_repeat_window_min") { if (!needNum(1, 1440)) return false; c.quarantineRepeatWindowMin = (int)d; }
        else if (key == "run_mode")
        {
            if (v != "scanner" && v != "satellite") { err = "run_mode: expected scanner or satellite"; return false; }
            c.runMode = v;
        }
        else if (key == "sat_mode")
        {
            if (v != "sstv" && v != "lrpt") { err = "sat_mode: expected sstv or lrpt"; return false; }
            c.satMode = v;
        }
        else if (key == "sat_freq_mhz") { if (!needNum(1, 7000)) return false; c.satFreqHz = d * 1e6; }
        else if (key == "sat_lrpt_variant")
        {
            if (v != "m2x" && v != "m2") { err = "sat_lrpt_variant: expected m2x or m2"; return false; }
            c.satLrptVariant = v;
        }
        else if (key == "sat_sstv_bw_khz") { if (!needNum(10, 200)) return false; c.satSstvBwHz = d * 1000.0; }
        else if (key == "http_bind") c.httpBind = v;
        else if (key == "http_port") { if (!needNum(1, 65535)) return false; c.httpPort = (int)d; }
        else if (key == "autostart") c.autostart = toBool(v);
        // Unknown keys are ignored so old/new config files stay compatible.
    }
    if (c.stopLevelDb > c.startLevelDb)
    {
        err = "stop_level_db must not exceed start_level_db";
        return false;
    }
    *this = c;
    return true;
}

bool Config::validReceiverName(const std::string& n)
{
    if (n.empty() || n.size() > 20) return false;
    for (char ch : n)
        if (!std::isalnum((unsigned char)ch) && ch != '_' && ch != '-') return false;
    return true;
}

bool Config::isGlobalKey(const std::string& k)
{
    static const char* g[] = {"recordings_dir", "lists_dir", "retention_days", "max_storage_gb", "max_other_count", "max_other_gb", "quarantine_repeat_count", "quarantine_repeat_window_min", "wav_policy", "wav_days", "quarantine", "quarantine_strikes", "quarantine_minutes", "quarantine_max_minutes", "quarantine_release_quiet_min", "quarantine_level_decay_min", "quarantine_cleared_ttl_min", "quarantine_voice_guard_h", "site", "hub_enabled", "hub_url", "hub_token", "hub_interval_s", "ignore_wideband", "wideband_radius_khz", "wideband_max_peak_db", "ignore_skirt", "skirt_merge_khz", "skirt_max_khz", "dataset_dir", "dataset_quarantine_mb", "dataset_quarantine_days", "dataset_max_per_freq", "exports_dir", "adsb_enabled", "adsb_source", "adsb_lat", "adsb_lon", "adsb_interval_s", "run_mode",
                              "http_bind", "http_port", "autostart", "sat_mode", "sat_freq_mhz",
                              "sat_lrpt_variant", "sat_sstv_bw_khz", "mp3_auto", "mp3_bitrate",
                              "telegram_enabled", "telegram_token", "telegram_chat", "telegram_filter", "telegram_lists",
                              "telegram_min_score", "telegram_min_duration_s", "telegram_per_min", "telegram_image",
                              "telegram_api_url", "telegram_proxy",
                              "icecast_enabled", "icecast_host", "icecast_port", "icecast_mount", "icecast_user", "icecast_password",
                              "icecast_name", "icecast_bitrate", "icecast_mode", "icecast_lists"};
    for (const char* s : g)
        if (k == s) return true;
    return false;
}

bool Config::forReceiver(const std::string& name, Config& out, std::string& err) const
{
    out = *this;
    out.receivers.clear();
    out.exports.clear();
    out.telegramTargets.clear();
    out.receiverName = name.empty() ? "main" : name;
    for (auto& r : receivers)
        if (r.name == name)
        {
            if (!out.fromMap(r.over, err)) { err = "receiver " + name + ": " + err; return false; }
            return true;
        }
    if (!receivers.empty() && !name.empty() && name != "main") { err = "no such receiver: " + name; return false; }
    return true;
}

std::vector<std::string> Config::receiverNames() const
{
    std::vector<std::string> v;
    for (auto& r : receivers) v.push_back(r.name);
    if (v.empty()) v.push_back("main");
    return v;
}

std::string Config::overToText(const std::map<std::string, std::string>& over)
{
    std::string s;
    for (auto& [k, v] : over) s += k + " = " + v + "\n";
    return s;
}

std::map<std::string, std::string> Config::overFromText(const std::string& text)
{
    std::map<std::string, std::string> kv;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line))
    {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        kv[trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
    }
    return kv;
}

bool Config::load(const std::string& path, std::string& err)
{
    std::ifstream f(path);
    if (!f) { err = "cannot open " + path; return false; }
    std::map<std::string, std::string> kv;
    std::vector<ReceiverSpec> rx;
    std::vector<ExportSpec> ex;
    std::vector<TelegramSpec> tg;
    std::string line;
    ReceiverSpec* cur = nullptr;
    ExportSpec* curEx = nullptr;
    TelegramSpec* curTg = nullptr;
    while (std::getline(f, line))
    {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (line[0] == '[')
        {
            size_t e = line.find(']');
            std::string head = e == std::string::npos ? "" : trim(line.substr(1, e - 1));
            if (head.rfind("telegram", 0) == 0 && validReceiverName(trim(head.substr(8))))
            {
                std::string nm = trim(head.substr(8));
                for (auto& r : tg)
                    if (r.name == nm) { err = "telegram " + nm + " defined twice"; return false; }
                tg.push_back({nm, {}});
                curTg = &tg.back();
                curEx = nullptr;
                cur = nullptr;
                continue;
            }
            if (head.rfind("export", 0) == 0 && validReceiverName(trim(head.substr(6))))
            {
                std::string nm = trim(head.substr(6));
                for (auto& r : ex)
                    if (r.name == nm) { err = "export " + nm + " defined twice"; return false; }
                ex.push_back({nm, {}});
                curEx = &ex.back();
                curTg = nullptr;
                cur = nullptr;
                continue;
            }
            if (head.rfind("rx", 0) != 0 || !validReceiverName(trim(head.substr(2))))
            {
                err = "bad section '" + line + "' (expected [rx NAME], [export NAME] or [telegram NAME])";
                return false;
            }
            std::string nm = trim(head.substr(2));
            for (auto& r : rx)
                if (r.name == nm) { err = "receiver " + nm + " defined twice"; return false; }
            rx.push_back({nm, {}});
            cur = &rx.back();
            curEx = nullptr;
            curTg = nullptr;
            continue;
        }
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = trim(line.substr(0, eq)), v = trim(line.substr(eq + 1));
        if (curTg) curTg->over[k] = v;
        else if (curEx) curEx->over[k] = v;
        else if (cur)
        {
            if (isGlobalKey(k)) { err = "receiver " + cur->name + ": " + k + " is a global setting"; return false; }
            cur->over[k] = v;
        }
        else kv[k] = v;
    }
    if (!fromMap(kv, err)) return false;
    receivers = rx;
    exports = ex;
    telegramTargets = tg;
    for (auto& r : receivers) // validate every overlay now
    {
        Config tmp;
        if (!forReceiver(r.name, tmp, err)) return false;
    }
    return true;
}

bool Config::save(const std::string& path) const
{
    std::ofstream f(path, std::ios::trunc);
    if (!f) return false;
    f << "# AirBandScan configuration (edited by the web UI)\n"
         "# Frequencies in MHz; ranges as lo-hi, comma separated.\n";
    for (auto& [k, v] : toMap())
        f << k << " = " << v << "\n";
    for (auto& r : receivers)
    {
        f << "\n[rx " << r.name << "]\n";
        for (auto& [k, v] : r.over) f << k << " = " << v << "\n";
    }
    for (auto& r : exports)
    {
        f << "\n[export " << r.name << "]\n";
        for (auto& [k, v] : r.over) f << k << " = " << v << "\n";
    }
    for (auto& r : telegramTargets)
    {
        f << "\n[telegram " << r.name << "]\n";
        for (auto& [k, v] : r.over) f << k << " = " << v << "\n";
    }
    f.close();
    // The file can hold the Telegram bot token: owner only.
    std::error_code ec;
    std::filesystem::permissions(path, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
                                 std::filesystem::perm_options::replace, ec);
    return !f.fail();
}
