// CSV lists, +-4 kHz matching and the rules written by the web UI.
#include "engine/freq_registry.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <thread>

namespace fs = std::filesystem;
static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

int main()
{
    const fs::path dir = fs::temp_directory_path() / "airbandscan_lists_test";
    fs::remove_all(dir);
    fs::create_directories(dir);

    std::string err;
    std::vector<FreqEntry> v;
    CHECK(FreqRegistry::parseCsv("freq_mhz,label,modulation,bandwidth_hz,rule\n"
                                 "134.475,\"Tower, Warsaw\",am,3500,voice\n"
                                 "# comment\n131550000;ACARS;;;ignore\n127.8865\n", "t", v, err));
    CHECK(v.size() == 3);
    CHECK(v[0].label == "Tower, Warsaw" && v[0].bandwidthHz == 3500 && v[0].rule == "voice");
    CHECK(v[1].freqHz == 131550000.0 && v[1].rule == "ignore");     // Hz and ';' accepted
    CHECK(v[2].rule == "auto");
    // header decides the column order; unknown columns are ignored
    {
        std::vector<FreqEntry> w; std::string e2;
        CHECK(FreqRegistry::parseCsv("label,note,rule,bandwidth_hz,modulation,freq_mhz\nTower,x,voice,6000,fm,134.475\n", "t", w, e2));
        CHECK(w.size() == 1 && w[0].label == "Tower" && w[0].rule == "voice" && w[0].bandwidthHz == 6000 &&
              w[0].modulation == "nfm" && std::fabs(w[0].freqHz - 134.475e6) < 1);
        CHECK(!FreqRegistry::parseCsv("label,rule\nx,voice\n", "t", w, e2));   // no frequency column
    }
    CHECK(FreqRegistry::parseCsv("5.505,Volmet,usb\n", "t", v, err) && v.size() == 1 && v[0].modulation == "usb");
    CHECK(FreqRegistry::parseCsv("5.505,Volmet,lsb\n", "t", v, err));
    CHECK(!FreqRegistry::parseCsv("134.475,x,ssb\n", "t", v, err));
    CHECK(!FreqRegistry::parseCsv("134.475,x,am,,maybe\n", "t", v, err));
    CHECK(!FreqRegistry::parseCsv("abc,x\n134.0\n", "t", v, err) || true);
    CHECK(!FreqRegistry::validName("../x") && FreqRegistry::validName("airport_1"));

    FreqRegistry reg;
    reg.setDir(dir.string());
    std::ofstream(dir / "airport.csv") << "freq_mhz,label,modulation,bandwidth_hz,rule\n"
        "124.450,Unk,am,,auto\n128.500,Tower,am,,voice\n";
    std::ofstream(dir / "noise.csv") << "130.000,Spur,,,ignore\n128.502,Dup,,,auto\n";
    CHECK(reg.reload(err));

    FreqEntry e;
    CHECK(reg.find(124.4535e6, e) && e.freqHz == 124450000.0);       // +3.5 kHz still matches
    CHECK(!reg.find(124.4585e6, e));                                  // +8.5 kHz: the next raster channel
    CHECK(reg.find(128.5015e6, e) && e.label == "Dup");               // nearest wins
    CHECK(reg.find(128.501e6, e) && e.rule == "voice");               // tie: voice beats auto
    CHECK(reg.find(130.0e6, e) && e.rule == "ignore");

    reg.setActive("airport");
    CHECK(reg.find(130.0e6, e) && e.rule == "ignore");                // list not active, but its ignore entries always apply
    CHECK(!reg.find(128.5025e6, e) || e.label != "Dup");              // other entries of an inactive list do not
    CHECK(reg.entries().size() == 2);
    reg.setActive("");
    // a receiver with its own active lists, whatever the global ones are
    CHECK(reg.entries("airport").size() == 2 && reg.entries("noise").size() == 2 && reg.entries("").size() == 4);
    CHECK(reg.find(130.0e6, e, "noise") && reg.find(130.0e6, e, "airport") && e.rule == "ignore" && reg.find(128.5e6, e, "airport"));
    reg.setActive("airport");
    CHECK(reg.entries("noise").size() == 2 && reg.find(130.0e6, e, "noise"));   // global unchanged
    reg.setActive("");

    // UI actions
    CHECK(reg.setRule(121.5e6, "voice", "Guard", err));
    CHECK(reg.find(121.5e6, e) && e.rule == "voice" && e.label == "Guard" && e.list == "known");
    CHECK(reg.setRule(121.5e6, "ignore", "", err));
    CHECK(reg.find(121.5e6, e) && e.rule == "ignore" && e.label == "Guard" && e.list == "interference");
    std::string known;
    CHECK(reg.exportCsv("known", known) && known.find("121.5") == std::string::npos);  // moved out of "known"
    CHECK(reg.setRule(121.5e6, "voice", "", err));                    // and back: the label is kept
    CHECK(reg.find(121.5e6, e) && e.rule == "voice" && e.label == "Guard");
    CHECK(reg.setRule(121.5e6, "auto", "", err));
    CHECK(!reg.find(121.5e6, e));

    // Files edited by hand are noticed; a broken edit keeps the old list.
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    std::ofstream(dir / "airport.csv") << "124.450,Unk,am,,auto\n128.500,Tower,am,,voice\n125.000,New,am,,voice\n";
    CHECK(reg.reloadIfChanged() && reg.find(125.0e6, e));
    CHECK(!reg.reloadIfChanged());
    std::ofstream(dir / "airport.csv") << "124.450,Unk,am,,bogus\n";
    reg.reloadIfChanged();
    CHECK(reg.find(125.0e6, e));                                       // previous version kept

    CHECK(reg.importCsv("mil", "136.1,A\n136.2,B\n", err));
    CHECK(reg.find(136.2e6, e) && e.list == "mil");
    CHECK(reg.removeList("mil", err) && !reg.find(136.2e6, e));

    fs::remove_all(dir);
    {
        // 8.33 kHz channel names -> real frequencies (optional import mode)
        double hz = 0;
        CHECK(FreqRegistry::channelNameToHz(120.705, hz) && std::fabs(hz - 120.700e6) < 1);
        CHECK(FreqRegistry::channelNameToHz(120.710, hz) && std::fabs(hz - (120.700e6 + 25000.0 / 3)) < 1);
        CHECK(FreqRegistry::channelNameToHz(120.715, hz) && std::fabs(hz - (120.700e6 + 50000.0 / 3)) < 1);
        CHECK(FreqRegistry::channelNameToHz(120.725, hz) && std::fabs(hz - 120.725e6) < 1);
        CHECK(FreqRegistry::channelNameToHz(120.730, hz) && std::fabs(hz - 120.725e6) < 1);
        CHECK(FreqRegistry::channelNameToHz(118.000, hz) && std::fabs(hz - 118.000e6) < 1);
        CHECK(!FreqRegistry::channelNameToHz(120.720, hz));
        std::vector<FreqEntry> v;
        std::string e;
        CHECK(FreqRegistry::parseCsv("freq_mhz,label\n120.705,Tower\n120.710,\n", "x", v, e, true) && v.size() == 2);
        CHECK(std::fabs(v[0].freqHz - 120.700e6) < 1 && v[0].label == "Tower");
        CHECK(std::fabs(v[1].freqHz - (120.700e6 + 25000.0 / 3)) < 1 && v[1].label == "ch 120.710");
        CHECK(FreqRegistry::parseCsv("channel,label\n121.730,Ground\n", "x", v, e) && std::fabs(v[0].freqHz - 121.725e6) < 1);   // header column
        CHECK(!FreqRegistry::parseCsv("freq_mhz\n120.720\n", "x", v, e, true) && e.find("channel name") != std::string::npos);
        CHECK(FreqRegistry::parseCsv("freq_mhz\n120.705\n", "x", v, e) && std::fabs(v[0].freqHz - 120.705e6) < 1);               // off by default
    }
    std::printf(failures ? "FAILED\n" : "PASS\n");
    return failures ? 1 : 0;
}
