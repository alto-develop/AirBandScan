#include "engine/dataset_store.h"

#include "engine/signal_types.h"
#include "util/log.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <set>

namespace fs = std::filesystem;

namespace
{
constexpr size_t kQueueDepth = 4;

// --- SHA-256 (FIPS 180-4) ---
struct Sha256
{
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uint64_t len = 0;
    uint8_t buf[64];
    size_t fill = 0;
    static uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
    void block(const uint8_t* p)
    {
        static const uint32_t k[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
            0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
            0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
            0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
            0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
            0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
        for (int i = 16; i < 64; ++i)
        {
            uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i)
        {
            uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25), ch = (e & f) ^ (~e & g);
            uint32_t t1 = hh + S1 + ch + k[i] + w[i];
            uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22), mj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + mj;
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    void update(const uint8_t* p, size_t n)
    {
        len += n;
        while (n)
        {
            size_t t = std::min(n, 64 - fill);
            std::memcpy(buf + fill, p, t);
            fill += t; p += t; n -= t;
            if (fill == 64) { block(buf); fill = 0; }
        }
    }
    std::string hex()
    {
        uint64_t bits = len * 8;
        uint8_t pad = 0x80;
        update(&pad, 1);
        uint8_t z = 0;
        while (fill != 56) update(&z, 1);
        uint8_t l[8];
        for (int i = 0; i < 8; ++i) l[i] = (uint8_t)(bits >> (56 - 8 * i));
        update(l, 8);
        char out[65];
        for (int i = 0; i < 8; ++i) std::snprintf(out + 8 * i, 9, "%08x", h[i]);
        return out;
    }
};

std::string esc(const std::string& s)
{
    std::string o = "\"";
    for (unsigned char c : s)
    {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c < 0x20) o += ' ';
        else o += (char)c;
    }
    return o + "\"";
}

std::string num(double v, int dec = 3)
{
    char b[64];
    std::snprintf(b, sizeof b, "%.*f", dec, std::isfinite(v) ? v : 0.0);
    return b;
}

std::string isoTime(int64_t ms)
{
    time_t t = (time_t)(ms / 1000);
    struct tm tmv;
    gmtime_r(&t, &tmv);
    char b[96];
    std::snprintf(b, sizeof b, "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min,
                  tmv.tm_sec, (int)(ms % 1000));
    return b;
}
} // namespace

std::string DatasetStore::sha256Hex(const void* data, size_t n)
{
    Sha256 s;
    s.update((const uint8_t*)data, n);
    return s.hex();
}

DatasetStore::DatasetStore() { th_ = std::thread([this] { run(); }); }

DatasetStore::~DatasetStore()
{
    {
        std::lock_guard<std::mutex> lk(mtx_);
        quit_ = true;
    }
    cv_.notify_all();
    if (th_.joinable()) th_.join();
}

void DatasetStore::configure(const std::string& dir, double quotaMb, int ttlDays)
{
    std::lock_guard<std::mutex> lk(mtx_);
    std::error_code ec;
    const fs::path ab = fs::absolute(dir, ec);   // a relative dataset_dir is resolved once, against the working directory of the process
    dir_ = ec ? dir : ab.string();
    quotaMb_ = quotaMb;
    ttlDays_ = ttlDays;
}

std::string DatasetStore::qdir() const { return (fs::path(dir_) / "quarantine").string(); }

bool DatasetStore::submit(DatasetCandidate&& c)
{
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (dir_.empty() || q_.size() >= kQueueDepth)
        {
            ++dropped_;
            return false;
        }
        q_.push_back(std::move(c));
    }
    cv_.notify_one();
    return true;
}

void DatasetStore::run()
{
    auto lastSweep = std::chrono::steady_clock::now();
    for (;;)
    {
        DatasetCandidate c;
        bool have = false;
        {
            std::unique_lock<std::mutex> lk(mtx_);
            cv_.wait_for(lk, std::chrono::minutes(10), [&] { return quit_ || !q_.empty(); });
            if (quit_) return;
            if (!q_.empty())
            {
                c = std::move(q_.front());
                q_.pop_front();
                have = true;
            }
        }
        if (int d = delayMs_) std::this_thread::sleep_for(std::chrono::milliseconds(d));
        if (have)
        {
            const int cap = maxPerFreq_;
            const long key = std::lround(c.freqHz / 1000.0);
            if (cap > 0)
            {
                if (idxDirty_.exchange(false)) rebuildIndex();
                if (unlabeledPerKhz_[key] >= cap) { ++skippedLimit_; continue; }   // enough unlabeled samples of this channel are waiting
            }
            if (write(c)) { ++written_; if (cap > 0) ++unlabeledPerKhz_[key]; }
            else ++failed_;
        }
        if (have || std::chrono::steady_clock::now() - lastSweep > std::chrono::minutes(10))
        {
            sweep();
            lastSweep = std::chrono::steady_clock::now();
        }
    }
}


namespace
{
void fftInPlace(std::vector<std::complex<double>>& a)
{
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i)
    {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1)
    {
        const double ang = -2.0 * M_PI / (double)len;
        const std::complex<double> wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len)
        {
            std::complex<double> w(1);
            for (size_t k = 0; k < len / 2; ++k)
            {
                const auto u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}
}

OccupiedBand measureOccupiedBand(const std::vector<std::complex<float>>& iq, double rate, double windowWidthHz)
{
    OccupiedBand r;
    const size_t N = 1024;
    if (iq.size() < N * 4 || rate <= 0) { r.reason = "clip_too_short"; return r; }
    std::vector<double> win(N), psd(N, 0.0);
    for (size_t i = 0; i < N; ++i) win[i] = 0.5 - 0.5 * std::cos(2.0 * M_PI * (double)i / (double)N);
    int segs = 0;
    std::vector<std::complex<double>> buf(N);
    for (size_t s = 0; s + N <= iq.size(); s += N / 2, ++segs)
    {
        for (size_t i = 0; i < N; ++i) buf[i] = std::complex<double>(iq[s + i]) * win[i];
        fftInPlace(buf);
        for (size_t k = 0; k < N; ++k) psd[(k + N / 2) % N] += std::norm(buf[k]);   // bin k of psd is centred on (k - N/2) * rate / N
    }
    const double binHz = rate / (double)N;
    // usable part of the window: the filter edge (-6 dB at windowWidth/2) and its roll-off are not trusted
    const double usable = 0.45 * windowWidthHz;
    std::vector<double> db(N, -300.0);
    std::vector<size_t> use;
    for (size_t k = 0; k < N; ++k)
        if (std::fabs(((double)k - (double)N / 2) * binHz) <= usable) use.push_back(k);
    for (size_t k = 1; k + 1 < N; ++k) db[k] = 10.0 * std::log10((psd[k - 1] + psd[k] + psd[k + 1]) / 3.0 / segs + 1e-20);   // 3-bin smoothing
    if (use.size() < 16) { r.reason = "clip_too_short"; return r; }
    std::vector<double> v;
    for (size_t k : use) v.push_back(db[k]);
    std::vector<double> sorted = v;
    std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 2, sorted.end());
    const double floorDb = sorted[sorted.size() / 2];
    const double peak = *std::max_element(v.begin(), v.end());
    r.peakOverFloorDb = peak - floorDb;
    long lo = -1, hi = -1;
    for (size_t k : use)
        if (db[k] >= floorDb + 6.0) { if (lo < 0) lo = (long)k; hi = (long)k; }
    if (lo < 0) { r.reason = "not_above_noise"; return r; }
    r.valid = true;
    r.lowHz = ((double)lo - (double)N / 2) * binHz - binHz / 2;
    r.highHz = ((double)hi - (double)N / 2) * binHz + binHz / 2;
    // Within ~12% of the window width of its edge the band is treated as cut by the window: the filter rolls off there, so a wider
    // signal (a comb, a TV sound carrier) still looks like it ends just inside it.
    r.atEdge = r.lowHz <= -0.38 * windowWidthHz || r.highHz >= 0.38 * windowWidthHz;
    return r;
}

bool DatasetStore::write(const DatasetCandidate& c)
{
    std::string dir;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        dir = dir_;
    }
    if (dir.empty() || c.iq.empty()) return false;
    std::error_code ec;
    fs::create_directories(qdir(), ec);
    if (ec) { logWrite("[dataset] cannot create %s: %s", qdir().c_str(), ec.message().c_str()); return false; }

    std::string safe = c.id;
    for (char& ch : safe) if (!(std::isalnum((unsigned char)ch) || ch == '-' || ch == '_' || ch == '.')) ch = '_';
    const std::string base = (fs::path(qdir()) / safe).string();
    const size_t bytes = c.iq.size() * sizeof(std::complex<float>);
    const std::string sha = sha256Hex(c.iq.data(), bytes);

    // Same content already stored (steady interference repeats): keep one copy.
    {
        std::ifstream m(base + ".sigmf-meta");
        if (m.good()) return true;
    }
    if (std::FILE* f = std::fopen((base + ".sigmf-data.part").c_str(), "wb"))
    {
        bool ok = std::fwrite(c.iq.data(), 1, bytes, f) == bytes;
        ok = std::fclose(f) == 0 && ok;
        if (!ok) { std::remove((base + ".sigmf-data.part").c_str()); return false; }
    }
    else return false;

    // Suggested box. Primary: the band measured on the clip itself. Fallback: the shape the scanner measured on the opening frame.
    // No box when nothing was measured or the band reaches the edge of the window (the real signal may be wider).
    const OccupiedBand occ = measureOccupiedBand(c.iq, c.iqRateHz, c.windowWidthHz);
    std::string boxSource = "none";
    double mLow = 0, mHigh = 0, margin = 0;
    bool atEdge = false;
    if (occ.valid) { boxSource = "clip_psd"; mLow = c.windowCenterHz + occ.lowHz; mHigh = c.windowCenterHz + occ.highHz; margin = std::max(100.0, 0.05 * (mHigh - mLow)); atEdge = occ.atEdge; }
    else if (c.bw6Hz >= 0 && c.measuredHighHz > c.measuredLowHz) { boxSource = "scanner_bw6"; mLow = c.measuredLowHz; mHigh = c.measuredHighHz; margin = c.boxMarginHz; atEdge = c.shapeAtScannerEdge; }
    const bool measured = boxSource != "none";
    const double lowEdge = mLow - margin, highEdge = mHigh + margin;
    const bool touches = measured && (atEdge || lowEdge <= c.windowCenterHz - c.windowWidthHz / 2 || highEdge >= c.windowCenterHz + c.windowWidthHz / 2);
    std::string reason = !measured ? "not_measured" : (boxSource == "scanner_bw6" && c.shapeAtScannerEdge ? "touches_scanner_window_edge" : "touches_capture_window_edge");
    const bool box = measured && !touches;
    std::ostringstream o;
    o << "{\n \"global\": {\"core:datatype\": \"cf32_le\", \"core:sample_rate\": " << num(c.iqRateHz, 1) << ", \"core:version\": \"1.2.0\",\n"
      << "  \"core:description\": " << esc("AirBandScan dataset candidate (not confirmed)") << ",\n"
      << "  \"core:hw\": " << esc(c.hardwareProfile) << ",\n"
      << "  \"abs:spec_version\": \"1\", \"abs:sample_id\": " << esc(sha) << ", \"abs:recording_id\": " << esc(c.id) << ",\n"
      << "  \"abs:source_system\": \"AirBandScan\", \"abs:sensor_id\": " << esc(c.sensorId) << ", \"abs:receiver\": " << esc(c.receiver) << ",\n"
      << "  \"abs:antenna\": " << esc(c.antenna) << ", \"abs:filter\": " << esc(c.filter) << ", \"abs:site\": " << esc(c.site) << ",\n"
      << "  \"abs:capture_profile\": " << esc(c.profile) << ", \"abs:freq_hz\": " << num(c.freqHz, 0) << ", \"abs:sdr_center_hz\": " << num(c.sdrCenterHz, 0)
      << ", \"abs:sdr_sample_rate_hz\": " << num(c.sdrRateHz, 0) << ", \"abs:gain_db\": " << num(c.gainDb, 1) << ", \"abs:converter_mhz\": " << num(c.converterMhz, 3) << ",\n"
      << "  \"abs:modulation\": " << esc(c.modulation) << ", \"abs:scan_mode\": " << esc(c.scanMode) << ", \"abs:peak_db\": " << num(c.peakDb, 1)
      << ", \"abs:snr_db\": " << num(c.snrDb, 1) << ", \"abs:jam_db\": " << num(c.jamDb, 1) << ", \"abs:dig_class\": " << esc(c.digClass) << ",\n"
      << "  \"abs:classifier_reason\": " << esc(c.classifierReason) << ", \"abs:declared_nonvoice_range\": " << (c.declaredNonvoice ? "true" : "false") << ",\n"
      << "  \"abs:window_center_hz\": " << num(c.windowCenterHz, 0) << ", \"abs:window_width_hz\": " << num(c.windowWidthHz, 0) << ", \"abs:iq_sample_rate_hz\": " << num(c.iqRateHz, 1) << ",\n"
      << "  \"abs:measured_from\": " << esc(boxSource) << ", \"abs:occupied_bw_hz\": " << (occ.valid ? num(occ.highHz - occ.lowHz, 0) : std::string("null"))
      << ", \"abs:occupied_peak_over_floor_db\": " << (occ.valid ? num(occ.peakOverFloorDb, 1) : std::string("null")) << ", \"abs:occupied_reason\": " << (occ.valid ? std::string("null") : esc(occ.reason)) << ",\n"
      << "  \"abs:shape_measured_at\": \"scanner_open_frame\", \"abs:bw6_hz\": " << (c.bw6Hz >= 0 ? num(c.bw6Hz, 0) : std::string("null")) << ", \"abs:bw15_hz\": " << (c.bw15Hz >= 0 ? num(c.bw15Hz, 0) : std::string("null")) << ",\n"
      << "  \"abs:touches_window_edge\": " << (measured ? (touches ? "true" : "false") : "null") << ", \"abs:box_uncertain\": " << (box ? "false" : "true")
      << ", \"abs:box_uncertain_reason\": " << (box ? "null" : esc(reason)) << ",\n"
      << "  \"abs:annotation_state\": \"unlabeled\", \"abs:source\": \"unknown\", \"abs:source_confirmed\": false},\n"
      << " \"captures\": [{\"core:sample_start\": 0, \"core:frequency\": " << num(c.freqHz, 0) << ", \"core:datetime\": " << esc(isoTime(c.startMs)) << "}],\n"
      << " \"annotations\": [";
    if (box)   // a suggestion only: absolute edges in Hz and the whole clip in time; a person confirms or corrects it
        o << "{\"core:sample_start\": 0, \"core:sample_count\": " << c.iq.size() << ", \"core:freq_lower_edge\": " << num(lowEdge, 0) << ", \"core:freq_upper_edge\": " << num(highEdge, 0)
          << ", \"core:label\": \"unconfirmed box\", \"abs:box_source\": " << esc(boxSource) << ", \"abs:box_confirmed\": false, \"abs:box_margin_hz\": " << num(margin, 0)
          << ", \"abs:measured_lower_edge_hz\": " << num(mLow, 0) << ", \"abs:measured_upper_edge_hz\": " << num(mHigh, 0) << "}";
    o << "]\n}\n";
    std::ofstream mf(base + ".sigmf-meta.part", std::ios::binary);
    mf << o.str();
    mf.close();
    if (!mf)
    {
        std::remove((base + ".sigmf-data.part").c_str());
        std::remove((base + ".sigmf-meta.part").c_str());
        return false;
    }
    fs::rename(base + ".sigmf-data.part", base + ".sigmf-data", ec);
    fs::rename(base + ".sigmf-meta.part", base + ".sigmf-meta", ec);   // the meta file appears last: it marks a complete sample
    return !ec;
}

int DatasetStore::purge(const std::string& id)
{
    idxDirty_ = true;
    std::string safe = id;
    for (char& ch : safe) if (!(std::isalnum((unsigned char)ch) || ch == '-' || ch == '_' || ch == '.')) ch = '_';
    std::string dir;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        dir = dir_;
        for (auto it = q_.begin(); it != q_.end();)   // not yet written
            if (it->id == id) { it = q_.erase(it); ++purged_; }
            else ++it;
    }
    if (dir.empty()) return 0;
    int n = 0;
    std::error_code ec;
    for (const char* ext : {".sigmf-data", ".sigmf-meta"})
        if (fs::remove(fs::path(qdir()) / (safe + ext), ec)) ++n;
    if (n) ++purged_;
    return n;
}

bool DatasetStore::annotate(const std::string& id, const std::string& type, const std::string& source, const std::string& note, const std::string& state)
{
    std::string dir;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        dir = dir_;
    }
    if (dir.empty()) return false;
    std::string safe = id;
    for (char& ch : safe) if (!(std::isalnum((unsigned char)ch) || ch == '-' || ch == '_' || ch == '.')) ch = '_';
    const fs::path p = fs::path(qdir()) / (safe + ".sigmf-meta");
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    std::string s((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    const std::string key = "  \"abs:annotation_state\"";
    const size_t a = s.find(key);
    const size_t b = a == std::string::npos ? a : s.find("},\n", a);
    if (a == std::string::npos || b == std::string::npos) return false;
    const bool cleared = type.empty();
    std::ostringstream o;
    o << "  \"abs:annotation_state\": " << esc(cleared ? "unlabeled" : state) << ", \"abs:signal_type\": " << esc(type)
      << ", \"abs:source\": " << esc(cleared || source.empty() ? "unknown" : source) << ", \"abs:source_confirmed\": "
      << (!cleared && !source.empty() && source != "unknown" ? "true" : "false") << ", \"abs:operator_comment\": " << esc(note);
    s.replace(a, b - a, o.str());
    const fs::path tmp = p.string() + ".part";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << s;
        if (!out) { std::error_code ec; fs::remove(tmp, ec); return false; }
    }
    std::error_code ec;
    fs::rename(tmp, p, ec);
    idxDirty_ = true;
    return !ec;
}

int DatasetStore::purgeByFreq(double freqHz, double matchHz)
{
    idxDirty_ = true;
    int n = 0;
    std::error_code ec;
    std::vector<std::string> ids;
    if (!fs::exists(qdir(), ec)) return 0;
    for (auto& e : fs::directory_iterator(qdir(), ec))
    {
        if (e.path().extension() != ".sigmf-meta") continue;
        std::ifstream f(e.path());
        std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        size_t p = s.find("\"abs:freq_hz\": ");
        if (p == std::string::npos) continue;
        double hz = std::atof(s.c_str() + p + 15);
        if (std::fabs(hz - freqHz) <= matchHz) ids.push_back(e.path().stem().string());
    }
    for (auto& id : ids) n += purge(id) > 0 ? 1 : 0;
    return n;
}

void DatasetStore::sweep()
{
    const uint64_t expiredBefore = expired_;
    struct MarkDirty { std::atomic<bool>& f; std::atomic<uint64_t>& e; uint64_t b; ~MarkDirty() { if (e != b) f = true; } } markDirty{idxDirty_, expired_, expiredBefore};
    std::string dir;
    double quota;
    int ttl;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        dir = dir_;
        quota = quotaMb_;
        ttl = ttlDays_;
    }
    if (dir.empty()) return;
    std::error_code ec;
    struct F { fs::path p; fs::file_time_type t; uintmax_t sz; };
    std::vector<F> files;
    if (!fs::exists(qdir(), ec)) return;
    const auto now = fs::file_time_type::clock::now();
    for (auto& e : fs::directory_iterator(qdir(), ec))
    {
        if (!e.is_regular_file(ec)) continue;
        if (e.path().extension() == ".part" && now - e.last_write_time(ec) > std::chrono::hours(1)) { fs::remove(e.path(), ec); continue; }
        files.push_back({e.path(), e.last_write_time(ec), e.file_size(ec)});
    }
    // Confirmed/rejected samples were judged by a person: TTL and quota leave them alone.
    {
        std::set<std::string> keep;
        for (auto& f : files)
            if (f.p.extension() == ".sigmf-meta")
            {
                std::ifstream m(f.p);
                std::string s((std::istreambuf_iterator<char>(m)), std::istreambuf_iterator<char>());
                if (s.find("\"abs:annotation_state\": \"unlabeled\"") == std::string::npos) keep.insert(f.p.stem().string());
            }
        for (auto it = files.begin(); it != files.end();)
        {
            std::string st = it->p.filename().string();
            const size_t dot = st.find(".sigmf");
            if (dot != std::string::npos) st = st.substr(0, dot);
            if (keep.count(st)) it = files.erase(it); else ++it;
        }
    }
    // TTL: the clip and its meta file share a stem and age
    for (auto it = files.begin(); it != files.end();)
        if (now - it->t > std::chrono::hours(24 * ttl)) { if (fs::remove(it->p, ec)) ++expired_; it = files.erase(it); }
        else ++it;
    uintmax_t total = 0;
    for (auto& f : files) total += f.sz;
    const uintmax_t cap = (uintmax_t)(quota * 1024.0 * 1024.0);
    if (total > cap)
    {
        std::sort(files.begin(), files.end(), [](const F& a, const F& b) { return a.t < b.t; });   // oldest first
        for (auto& f : files)
        {
            if (total <= cap) break;
            if (fs::remove(f.p, ec)) { total -= std::min(total, f.sz); ++expired_; }
        }
    }
}

namespace
{
uint32_t crcTable(int i)
{
    static uint32_t t[256];
    static bool init = false;
    if (!init)
    {
        for (uint32_t n = 0; n < 256; ++n)
        {
            uint32_t c = n;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[n] = c;
        }
        init = true;
    }
    return t[i];
}
uint32_t crc32Update(uint32_t crc, const unsigned char* p, size_t n)
{
    crc = ~crc;
    for (size_t i = 0; i < n; ++i) crc = crcTable((crc ^ p[i]) & 0xFF) ^ (crc >> 8);
    return ~crc;
}

// Minimal ZIP writer: method 0 (stored), no ZIP64 (the caller keeps below 4 GB and 65535 entries).
class ZipOut
{
public:
    explicit ZipOut(const std::string& path) : f_(path, std::ios::binary | std::ios::trunc) {}
    bool ok() const { return (bool)f_; }
    uint64_t size() const { return pos_; }
    bool addMem(const std::string& name, const std::string& data) { return add(name, nullptr, &data); }
    bool addFile(const std::string& name, const std::string& path) { return add(name, &path, nullptr); }
    bool finish()
    {
        const uint64_t cdStart = pos_;
        for (auto& e : dir_)
        {
            w32(0x02014b50); w16(20); w16(20); w16(0); w16(0); w16(0); w16(0x21); w32(e.crc); w32(e.size); w32(e.size);
            w16((uint16_t)e.name.size()); w16(0); w16(0); w16(0); w16(0); w32(0); w32(e.off);
            raw(e.name.data(), e.name.size());
        }
        const uint64_t cdSize = pos_ - cdStart;
        w32(0x06054b50); w16(0); w16(0); w16((uint16_t)dir_.size()); w16((uint16_t)dir_.size()); w32((uint32_t)cdSize); w32((uint32_t)cdStart); w16(0);
        f_.flush();
        return (bool)f_;
    }

private:
    struct E { std::string name; uint32_t crc, size, off; };
    bool add(const std::string& name, const std::string* path, const std::string* mem)
    {
        if (dir_.size() >= 65000 || pos_ > 3500000000ull) return false;
        uint32_t crc = 0;
        uint64_t size = 0;
        if (mem)
        {
            crc = crc32Update(0, (const unsigned char*)mem->data(), mem->size());
            size = mem->size();
        }
        else
        {
            std::ifstream in(*path, std::ios::binary);
            if (!in) return false;
            std::vector<unsigned char> buf(1 << 16);
            while (in)
            {
                in.read((char*)buf.data(), (std::streamsize)buf.size());
                const size_t n = (size_t)in.gcount();
                crc = crc32Update(crc, buf.data(), n);
                size += n;
            }
        }
        if (size > 3500000000ull) return false;
        E e{name, crc, (uint32_t)size, (uint32_t)pos_};
        w32(0x04034b50); w16(20); w16(0); w16(0); w16(0); w16(0x21); w32(crc); w32(e.size); w32(e.size); w16((uint16_t)name.size()); w16(0);
        raw(name.data(), name.size());
        if (mem) raw(mem->data(), mem->size());
        else
        {
            std::ifstream in(*path, std::ios::binary);
            std::vector<char> buf(1 << 16);
            uint64_t left = size;
            while (left && in)
            {
                in.read(buf.data(), (std::streamsize)std::min<uint64_t>(buf.size(), left));
                const size_t n = (size_t)in.gcount();
                if (!n) break;
                raw(buf.data(), n);
                left -= n;
            }
            if (left) return false;   // the file shrank while we copied it
        }
        dir_.push_back(e);
        return (bool)f_;
    }
    void raw(const void* p, size_t n) { f_.write((const char*)p, (std::streamsize)n); pos_ += n; }
    void w16(uint16_t v) { unsigned char b[2] = {(unsigned char)v, (unsigned char)(v >> 8)}; raw(b, 2); }
    void w32(uint32_t v) { unsigned char b[4] = {(unsigned char)v, (unsigned char)(v >> 8), (unsigned char)(v >> 16), (unsigned char)(v >> 24)}; raw(b, 4); }

    std::ofstream f_;
    uint64_t pos_ = 0;
    std::vector<E> dir_;
};

// Raw (still JSON-escaped) string value of  "key": "...."  in our own meta files; empty when missing.
std::string metaStr(const std::string& s, const std::string& key)
{
    const std::string k = "\"" + key + "\": \"";
    size_t p = s.find(k);
    if (p == std::string::npos) return "";
    p += k.size();
    std::string out;
    for (; p < s.size() && s[p] != '"'; ++p)
    {
        out += s[p];
        if (s[p] == '\\' && p + 1 < s.size()) out += s[++p];
    }
    return out;
}
double metaNum(const std::string& s, const std::string& key, double def = 0)
{
    const std::string k = "\"" + key + "\": ";
    size_t p = s.find(k);
    return p == std::string::npos ? def : std::atof(s.c_str() + p + k.size());
}
std::string csvCell(std::string v)
{
    for (char& c : v) if (c == '"' || c == ',' || c == '\n' || c == '\r' || c == '\\') c = ' ';
    return v;
}
}

void DatasetStore::rebuildIndex()
{
    unlabeledPerKhz_.clear();
    std::error_code ec;
    std::string dir;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        dir = dir_;
    }
    if (dir.empty() || !fs::exists(qdir(), ec)) return;
    for (auto& e : fs::directory_iterator(qdir(), ec))
        if (e.is_regular_file(ec) && e.path().extension() == ".sigmf-meta")
        {
            std::ifstream in(e.path(), std::ios::binary);
            std::string m((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            if (metaStr(m, "abs:annotation_state") == "unlabeled") ++unlabeledPerKhz_[std::lround(metaNum(m, "abs:freq_hz") / 1000.0)];
        }
}

DatasetStore::ExportResult DatasetStore::exportZip(const std::string& outPath, bool includeUnconfirmedNoise)
{
    ExportResult res;
    res.path = outPath;
    std::error_code ec;
    if (dir_.empty() || !fs::exists(qdir(), ec)) { res.error = "no dataset clips"; return res; }
    fs::create_directories(fs::path(outPath).parent_path(), ec);
    const std::string tmp = outPath + ".part";
    ZipOut z(tmp);
    if (!z.ok()) { res.error = "cannot create " + tmp; return res; }

    std::vector<fs::path> metas;
    for (auto& e : fs::directory_iterator(qdir(), ec))
        if (e.is_regular_file(ec) && e.path().extension() == ".sigmf-meta") metas.push_back(e.path());
    std::sort(metas.begin(), metas.end());

    std::ostringstream man, csv;
    csv << "sample_id,iq_file,meta_file,signal_type,signal_family,global_class_id,annotation_state,source,source_confirmed,freq_hz,receiver,capture_profile,iq_sample_rate_hz,duration_s,recording_id,comment\n";
    man << "{\n \"export_version\": 1, \"source_system\": \"AirBandScan\", \"spec_version\": \"1\",\n"
        << " \"class_registry\": {\"registry_id\": \"urh_rf_classes\", \"registry_version\": \"1.0.0\"},\n"
        << " \"privacy\": \"Only clips of confirmed non-voice samples. Voice and doubtful IQ is never stored.\",\n \"samples\": [";
    bool first = true;
    for (auto& mp : metas)
    {
        std::ifstream in(mp, std::ios::binary);
        std::string m((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const std::string state = metaStr(m, "abs:annotation_state"), type = metaStr(m, "abs:signal_type");
        const bool okState = state == "confirmed" || (includeUnconfirmedNoise && state == "unlabeled" && type == "plain_noise");
        const std::string stem = mp.stem().string();
        const fs::path data = fs::path(qdir()) / (stem + ".sigmf-data");
        if (!okState || type.empty() || !fs::exists(data, ec)) { ++res.skipped; continue; }
        const std::string sid = metaStr(m, "abs:sample_id");
        if (sid.size() != 64) { ++res.skipped; continue; }
        const double rate = metaNum(m, "core:sample_rate");
        const double dur = rate > 0 ? (double)fs::file_size(data, ec) / 8.0 / rate : 0;
        const int gid = sigtypes::registryId(type);
        const std::string iqName = "iq/" + sid + ".sigmf-data", metaName = "iq/" + sid + ".sigmf-meta";
        if (!z.addFile(iqName, data.string()) || !z.addFile(metaName, mp.string())) { res.error = "zip write failed (size limit or disk)"; break; }
        char durb[32];
        std::snprintf(durb, sizeof(durb), "%.2f", dur);
        man << (first ? "\n" : ",\n") << "  {\"sample_id\": \"" << sid << "\", \"iq_file\": \"" << iqName << "\", \"meta_file\": \"" << metaName << "\", "
            << "\"signal_type\": \"" << type << "\", \"signal_family\": \"" << sigtypes::family(type) << "\", \"global_class_id\": " << (gid >= 0 ? std::to_string(gid) : "null") << ", "
            << "\"annotation_state\": \"" << state << "\", "
            << "\"box_uncertain\": " << (m.find("\"abs:box_uncertain\": false") != std::string::npos ? "false" : "true") << ", \"bw6_hz\": " << (m.find("\"abs:bw6_hz\": null") != std::string::npos || m.find("\"abs:bw6_hz\"") == std::string::npos ? std::string("null") : num(metaNum(m, "abs:bw6_hz"), 0)) << ", \"window_width_hz\": " << num(metaNum(m, "abs:window_width_hz"), 0) << ", \"source\": \"" << metaStr(m, "abs:source") << "\", \"source_confirmed\": " << (m.find("\"abs:source_confirmed\": true") != std::string::npos ? "true" : "false") << ", "
            << "\"freq_hz\": " << num(metaNum(m, "abs:freq_hz"), 0) << ", \"receiver\": \"" << metaStr(m, "abs:receiver") << "\", \"capture_profile\": \"" << metaStr(m, "abs:capture_profile") << "\", "
            << "\"iq_sample_rate_hz\": " << num(rate, 1) << ", \"duration_s\": " << durb << ", \"recording_id\": \"" << metaStr(m, "abs:recording_id") << "\", "
            << "\"comment\": \"" << metaStr(m, "abs:operator_comment") << "\"}";
        first = false;
        csv << sid << ',' << iqName << ',' << metaName << ',' << type << ',' << sigtypes::family(type) << ',' << (gid >= 0 ? std::to_string(gid) : "") << ',' << state << ','
            << metaStr(m, "abs:source") << ',' << (m.find("\"abs:source_confirmed\": true") != std::string::npos ? "true" : "false") << ',' << num(metaNum(m, "abs:freq_hz"), 0) << ','
            << csvCell(metaStr(m, "abs:receiver")) << ',' << csvCell(metaStr(m, "abs:capture_profile")) << ',' << num(rate, 1) << ',' << durb << ',' << csvCell(metaStr(m, "abs:recording_id")) << ','
            << csvCell(metaStr(m, "abs:operator_comment")) << '\n';
        ++res.samples;
    }
    man << "\n ],\n \"count\": " << res.samples << "\n}\n";
    if (res.error.empty())
    {
        const std::string readme =
            "AirBandScan dataset export\n\nsamples: iq/<sample_id>.sigmf-data (cf32_le) + .sigmf-meta (SigMF with abs: fields)\n"
            "manifest.json / manifest.csv: type, class id (urh_rf_classes 1.0.0; empty = no id yet), source, frequency, rate.\n"
            "No YOLO boxes are included: the person confirmed the class of the clip, not its frequency box.\n"
            "Only confirmed non-voice samples are exported. Sample IDs are SHA-256 of the IQ file.\n";
        if (!z.addMem("manifest.json", man.str()) || !z.addMem("manifest.csv", csv.str()) || !z.addMem("README.txt", readme) || !z.finish())
            res.error = "zip write failed";
    }
    res.bytes = z.size();
    if (!res.error.empty() || res.samples == 0)
    {
        fs::remove(tmp, ec);
        if (res.error.empty()) res.error = "no confirmed samples to export";
        return res;
    }
    fs::rename(tmp, outPath, ec);
    if (ec) res.error = "rename failed: " + ec.message();
    return res;
}

DatasetStore::Stats DatasetStore::stats()
{
    Stats s;
    s.skippedLimit = skippedLimit_; s.written = written_; s.dropped = dropped_; s.purged = purged_; s.expired = expired_; s.failed = failed_;
    std::string dir;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        dir = dir_;
    }
    s.dir = dir;
    if (!dir.empty())
    {
        std::error_code ec;
        if (fs::exists(qdir(), ec))
            for (auto& e : fs::directory_iterator(qdir(), ec))
                if (e.is_regular_file(ec) && e.path().extension() == ".sigmf-meta") ++s.files;
        if (fs::exists(qdir(), ec))
            for (auto& e : fs::directory_iterator(qdir(), ec))
                if (e.is_regular_file(ec)) s.bytes += e.file_size(ec);
    }
    return s;
}
