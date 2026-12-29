// Receiver sections in the config file.
#include "engine/config.h"
#include <cstdio>
#include <fstream>

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

int main()
{
    const char* path = "config_test.conf";
    {
        std::ofstream f(path);
        f << "device = rtlsdr\nranges = 118-136\nvoice_threshold = 0.5\n\n"
             "[rx north]\ndevice_serial = 0001\nppm = -1.5\nranges = 118-122\nscan_mode = lists\n\n"
             "[rx south]\nranges = 123-136\nvoice_threshold = 0.6\n";
    }
    Config c;
    std::string err;
    CHECK(c.load(path, err));
    {
        Config h;
        std::string e;
        CHECK(h.fromMap({{"modulation", "usb"}, {"converter_mhz", "125"}}, e) && h.modulation == "usb" && h.converterHz == 125e6);
        CHECK(h.toMap().at("converter_mhz") == "125");
        CHECK(!h.fromMap({{"modulation", "ssb"}}, e));
        CHECK(h.fromMap({{"wav_policy", "mp3_only"}, {"wav_days", "7"}}, e) && h.wavPolicy == "mp3_only" && h.wavDays == 7);
        CHECK(!h.fromMap({{"wav_policy", "delete"}}, e));
        CHECK(h.fromMap({{"antijam_adapt", "1"}, {"antijam_max_db", "12"}, {"quarantine", "1"}, {"quarantine_strikes", "4"}}, e) &&
              h.antijamAdapt && h.antijamMaxDb == 12 && h.quarantine && h.quarantineStrikes == 4 && h.toMap().at("quarantine") == "1");
        CHECK(!h.fromMap({{"quarantine_strikes", "1"}}, e));
        {   // anti-jam quiet release / level decay: opt-in, global
            Config d;
            CHECK(d.quarantineReleaseQuietMin == 0 && d.quarantineLevelDecayMin == 0 && d.quarantineClearedTtlMin == 10);
            CHECK(d.fromMap({{"quarantine_release_quiet_min", "15"}, {"quarantine_level_decay_min", "60"}, {"quarantine_cleared_ttl_min", "5"}}, e) &&
                  d.quarantineReleaseQuietMin == 15 && d.quarantineLevelDecayMin == 60 && d.quarantineClearedTtlMin == 5);
            CHECK(d.toMap().at("quarantine_release_quiet_min") == "15");
            CHECK(d.fromMap({{"max_other_count", "3000"}, {"max_other_gb", "2"}, {"quarantine_repeat_count", "6"}, {"quarantine_repeat_window_min", "10"}}, e) &&
                  d.maxOtherCount == 3000 && d.quarantineRepeatCount == 6 && d.maxOtherGb == 2.0);
            CHECK(!d.fromMap({{"quarantine_repeat_window_min", "0"}}, e) && !d.fromMap({{"max_other_count", "-1"}}, e));
            CHECK(!d.fromMap({{"quarantine_release_quiet_min", "-1"}}, e) && !d.fromMap({{"quarantine_cleared_ttl_min", "0"}}, e));
        }
        {
            Config w;
            CHECK(!w.ignoreWideband && !w.ruleVoiceNeedsSpeech);   // both off by default
            CHECK(w.fromMap({{"ignore_wideband", "1"}, {"wideband_radius_khz", "40"}, {"wideband_max_peak_db", "10"}, {"rule_voice_needs_speech", "1"}}, e) &&
                  w.ignoreWideband && w.widebandRadiusKhz == 40 && w.widebandMaxPeakDb == 10 && w.ruleVoiceNeedsSpeech && w.toMap().at("ignore_wideband") == "1");
            CHECK(!w.fromMap({{"wideband_radius_khz", "500"}}, e));
            CHECK(w.fromMap({{"ignore_skirt", "1"}, {"skirt_merge_khz", "80"}, {"skirt_max_khz", "300"}}, e) && w.ignoreSkirt && w.skirtMergeKhz == 80 && w.skirtMaxKhz == 300 && w.toMap().at("ignore_skirt") == "1");
            CHECK(!w.fromMap({{"skirt_max_khz", "900"}}, e));
            CHECK(!w.datasetBench && w.fromMap({{"dataset_bench", "1"}}, e) && w.datasetBench && w.toMap().at("dataset_bench") == "1");
            Config id;
            CHECK(id.fromMap({{"sensor_id", "abs_node01_hf_rsp1"}, {"antenna", "loop 5-30 MHz"}, {"filter", "none"}, {"site", "roof"}}, e) &&
                  id.sensorId == "abs_node01_hf_rsp1" && id.antenna == "loop 5-30 MHz" && id.site == "roof" && id.toMap().at("sensor_id") == "abs_node01_hf_rsp1");
            CHECK(!id.fromMap({{"sensor_id", "Abs Node"}}, e) && !id.fromMap({{"sensor_id", std::string(65, 'a')}}, e));
            CHECK(Config::isGlobalKey("site") && !Config::isGlobalKey("sensor_id"));
            Config hb;
            CHECK(!hb.hubEnabled && hb.hubIntervalS == 10 && hb.fromMap({{"hub_enabled", "1"}, {"hub_url", "http://192.168.1.10:8084"}, {"hub_token", "t"}, {"hub_interval_s", "30"},
                  {"independence_group", "roof_a"}, {"hardware_profile", "sdrplay_rsp1"}}, e) && hb.hubEnabled && hb.hubUrl == "http://192.168.1.10:8084" && hb.hubIntervalS == 30 && hb.independenceGroup == "roof_a");
            CHECK(!hb.fromMap({{"hub_url", "ftp://x"}}, e) && !hb.fromMap({{"hub_url", "http://a b"}}, e) && !hb.fromMap({{"hub_interval_s", "1"}}, e) && !hb.fromMap({{"independence_group", "a b"}}, e));
            CHECK(Config::isGlobalKey("hub_token") && !Config::isGlobalKey("independence_group"));
            Config g;
            CHECK(!g.listsInRanges && g.fromMap({{"lists_in_ranges", "1"}}, e) && g.listsInRanges && g.toMap().at("lists_in_ranges") == "1");
            CHECK(g.antijamGainOverloads == 20 && g.quarantineVoiceGuardH == 6);
            CHECK(g.fromMap({{"antijam_gain_overloads", "0"}, {"quarantine_voice_guard_h", "12"}}, e) && g.antijamGainOverloads == 0 && g.quarantineVoiceGuardH == 12);
            CHECK(Config::isGlobalKey("quarantine_voice_guard_h") && !Config::isGlobalKey("antijam_gain_overloads"));
            CHECK(Config::isGlobalKey("ignore_wideband") && !Config::isGlobalKey("rule_voice_needs_speech"));
        }
        CHECK(h.fromMap({{"center_avoid_khz", "100"}}, e) && h.centerAvoidKhz == 100 && h.toMap().at("center_avoid_khz") == "100");
        CHECK(!h.fromMap({{"center_avoid_khz", "900"}}, e));
        CHECK(Config::isGlobalKey("quarantine") && !Config::isGlobalKey("antijam_adapt"));
        CHECK(h.fromMap({{"sdrplay_ifgr", "40"}, {"sdrplay_lna_state", "2"}}, e) && h.sdrplayIfgr == 40 && h.sdrplayLna == 2);
        CHECK(!h.fromMap({{"sdrplay_ifgr", "70"}}, e));
        CHECK(!h.fromMap({{"sdrplay_lna_state", "12"}}, e));
        CHECK(!h.fromMap({{"vad_engine", "onnx"}}, e));
    }
    {
        // [export NAME] sections load, save and reload; bad ones are refused
        std::ofstream("cfg_export.conf") << "exports_dir = out\n[rx a]\nppm = 1\n[export ham]\nlists = ham\ntime = 03:00\ntelegram_chat = -100222\n[export aero]\nevery_hours = 6\n";
        Config x;
        std::string e;
        CHECK(x.load("cfg_export.conf", e) && x.exports.size() == 2 && x.receivers.size() == 1 && x.exportsDir == "out");
        CHECK(x.exports[0].name == "ham" && x.exports[0].over.at("telegram_chat") == "-100222");
        CHECK(x.save("cfg_export2.conf"));
        Config y;
        CHECK(y.load("cfg_export2.conf", e) && y.exports.size() == 2 && y.receivers.size() == 1 && y.receivers[0].over.at("ppm") == "1");
        Config z;
        CHECK(!z.load("cfg_export_bad.conf", e));
        std::ofstream("cfg_export_bad.conf") << "[export ham]\n[export ham]\n";
        CHECK(!z.load("cfg_export_bad.conf", e));
        std::remove("cfg_export.conf"); std::remove("cfg_export2.conf"); std::remove("cfg_export_bad.conf");
    }
    CHECK(c.receivers.size() == 2 && c.receiverNames()[1] == "south");
    Config n, s;
    CHECK(c.forReceiver("north", n, err) && n.deviceSerial == "0001" && n.scanMode == "lists" && n.receiverName == "north");
    CHECK(c.forReceiver("south", s, err) && s.scanMode == "search" && s.voiceThreshold == 0.6 && s.device == "rtlsdr");
    CHECK(n.ppm == -1.5 && s.ppm == 0.0);                  // ppm can differ per receiver
    CHECK(c.voiceThreshold == 0.5);                       // base untouched
    CHECK(!c.forReceiver("nobody", n, err));

    CHECK(c.save("config_test2.conf"));
    Config d;
    CHECK(d.load("config_test2.conf", err) && d.receivers.size() == 2 && d.receivers[0].over.count("device_serial"));

    { std::ofstream f(path); f << "[rx a]\nhttp_port = 9\n"; }
    CHECK(!Config().load(path, err));                     // global key inside a receiver
    { std::ofstream f(path); f << "[rx a]\nscan_mode = bogus\n"; }
    CHECK(!Config().load(path, err));                     // bad value is caught at load
    { std::ofstream f(path); f << "[rx a]\n[rx a]\n"; }
    CHECK(!Config().load(path, err));                     // duplicate name
    { std::ofstream f(path); f << "device = rtlsdr\n"; }
    Config e;
    CHECK(e.load(path, err) && e.receiverNames().size() == 1 && e.receiverNames()[0] == "main");

    std::remove(path);
    std::remove("config_test2.conf");
    std::printf(failures ? "FAILED\n" : "PASS\n");
    return failures ? 1 : 0;
}
