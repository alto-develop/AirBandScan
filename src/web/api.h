// REST API + static web UI for AirBandScan.
#pragma once

#include "engine/config.h"
#include "engine/freq_registry.h"
#include "engine/quarantine.h"
#include "adsb/adsb.h"
#include "export/exporter.h"
#include "notify/icecast.h"
#include "notify/hub.h"
#include "notify/telegram.h"
#include "engine/recording_store.h"
#include "engine/dataset_store.h"
#include "engine/scanner.h"
#include "sat/image_store.h"
#include "sat/sat_receiver.h"
#include "web/http_server.h"

#include <memory>
#include <mutex>
#include <vector>
#include <string>

struct App
{
    std::mutex cfgMtx;
    Config cfg;
    std::string cfgPath = "airband.conf";
    RecordingStore store;
    DatasetStore dataset;   // declared before the receivers: outlives them
    FreqRegistry registry;
    Quarantine quarantine;
    TelegramNotifier telegram{store, registry};
    IcecastStreamer icecast{registry};
    ExportManager exporter{store, registry, telegram};
    AdsbMonitor adsb;
    // One scanner per receiver ([rx NAME] sections; "main" when none are defined).
    struct Receiver
    {
        std::string name;
        std::unique_ptr<Scanner> sc;
        std::string error; // last start error
    };
    std::vector<std::unique_ptr<Receiver>> rxs; // guarded by ctlMtx / rxMtx
    std::mutex rxMtx;
    std::vector<HubSensor> hubSensors();   // state per receiver: /api/interference and the Hub push
    HubReporter hub;                        // declared after rxs: stops before the receivers go away
    Scanner* scannerFor(const std::string& name);   // nullptr when unknown; default = first
    std::string firstReceiver();
    ImageStore images;
    SatReceiver sat{images};
    HttpServer http;

    // One SDR: either the airband scanner or the satellite receiver runs.
    std::mutex ctlMtx; // serialises start/stop/restart
    bool startActive(std::string& err);  // whatever cfg.runMode says
    bool startScanner(std::string& err);               // (re)start every receiver
    bool startReceiver(const std::string& name, std::string& err);
    void stopReceiver(const std::string& name);
    void refreshReceivers(const Config& c); // create/remove scanners to match the config
    void applyLists(const Config& c); // lists dir + active lists, then reload
    bool startSat(std::string& err);
    void stopAll();
    void stopScanner() { stopAll(); }
    void setStoreRoots(const Config& c);

    HttpResponse route(const HttpRequest& req);
    HttpResponse routeSat(const HttpRequest& req);
    std::string runMode();
};
