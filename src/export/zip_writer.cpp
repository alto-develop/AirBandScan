#include "export/zip_writer.h"

#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>

namespace
{
const uint32_t* table()
{
    static uint32_t t[256];
    static bool init = [] {
        for (uint32_t i = 0; i < 256; ++i)
        {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return true;
    }();
    (void)init;
    return t;
}
void le16(std::string& s, uint16_t v) { s.push_back((char)(v & 255)); s.push_back((char)(v >> 8)); }
void le32(std::string& s, uint32_t v) { le16(s, (uint16_t)(v & 0xFFFF)); le16(s, (uint16_t)(v >> 16)); }
void dos(int64_t ms, uint16_t& t, uint16_t& d)
{
    std::time_t tt = (std::time_t)(ms / 1000);
    std::tm tm{};
    localtime_r(&tt, &tm);
    int y = std::max(1980, tm.tm_year + 1900);
    t = (uint16_t)((tm.tm_hour << 11) | (tm.tm_min << 5) | (tm.tm_sec / 2));
    d = (uint16_t)(((y - 1980) << 9) | ((tm.tm_mon + 1) << 5) | tm.tm_mday);
}
} // namespace

uint32_t ZipWriter::crc32(const uint8_t* p, size_t n, uint32_t crc)
{
    const uint32_t* t = table();
    crc = ~crc;
    for (size_t i = 0; i < n; ++i) crc = t[(crc ^ p[i]) & 255] ^ (crc >> 8);
    return ~crc;
}

ZipWriter::~ZipWriter()
{
    if (f_) std::fclose(f_);
}

bool ZipWriter::open(const std::string& path, std::string& err)
{
    f_ = std::fopen(path.c_str(), "wb");
    if (!f_) { err = "cannot create " + path; return false; }
    pos_ = 0;
    entries_.clear();
    return true;
}

bool ZipWriter::put(const void* p, size_t n)
{
    if (n && std::fwrite(p, 1, n, f_) != n) return false;
    pos_ += n;
    return true;
}

bool ZipWriter::header(const std::string& name, uint16_t t, uint16_t d, uint32_t crc, uint32_t size, std::string& err)
{
    std::string h;
    le32(h, 0x04034b50);
    le16(h, 20);
    le16(h, 0x0800);   // UTF-8 names
    le16(h, 0);        // stored
    le16(h, t);
    le16(h, d);
    le32(h, crc);
    le32(h, size);
    le32(h, size);
    le16(h, (uint16_t)name.size());
    le16(h, 0);
    h += name;
    if (!put(h.data(), h.size())) { err = "write error"; return false; }
    return true;
}

bool ZipWriter::addData(const std::string& name, const std::string& data, int64_t mtimeMs, std::string& err)
{
    if (!f_) { err = "zip not open"; return false; }
    if (data.size() > 0xFFFFFFF0u || pos_ > 0xF0000000ull) { err = "archive too large for ZIP32"; return false; }
    Entry e{name, crc32((const uint8_t*)data.data(), data.size()), (uint32_t)data.size(), (uint32_t)pos_, 0, 0};
    dos(mtimeMs, e.dosTime, e.dosDate);
    if (!header(name, e.dosTime, e.dosDate, e.crc, e.size, err)) return false;
    if (!put(data.data(), data.size())) { err = "write error"; return false; }
    entries_.push_back(e);
    return true;
}

bool ZipWriter::addFile(const std::string& name, const std::string& diskPath, std::string& err)
{
    std::ifstream in(diskPath, std::ios::binary);
    if (!in) { err = "cannot read " + diskPath; return false; }
    std::string data((std::istreambuf_iterator<char>(in)), {});
    std::error_code ec;
    auto ft = std::filesystem::last_write_time(diskPath, ec);
    int64_t ms = (int64_t)std::time(nullptr) * 1000;
    if (!ec)
    {
        auto sys = std::chrono::time_point_cast<std::chrono::milliseconds>(
            ft - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
        ms = sys.time_since_epoch().count();
    }
    return addData(name, data, ms, err);
}

bool ZipWriter::close(std::string& err)
{
    if (!f_) return true;
    const uint32_t cdStart = (uint32_t)pos_;
    for (auto& e : entries_)
    {
        std::string h;
        le32(h, 0x02014b50);
        le16(h, 20);
        le16(h, 20);
        le16(h, 0x0800);
        le16(h, 0);
        le16(h, e.dosTime);
        le16(h, e.dosDate);
        le32(h, e.crc);
        le32(h, e.size);
        le32(h, e.size);
        le16(h, (uint16_t)e.name.size());
        le16(h, 0);
        le16(h, 0);
        le16(h, 0);
        le16(h, 0);
        le32(h, 0);
        le32(h, e.offset);
        h += e.name;
        if (!put(h.data(), h.size())) { err = "write error"; return false; }
    }
    std::string end;
    le32(end, 0x06054b50);
    le16(end, 0);
    le16(end, 0);
    le16(end, (uint16_t)entries_.size());
    le16(end, (uint16_t)entries_.size());
    le32(end, (uint32_t)pos_ - cdStart);
    le32(end, cdStart);
    le16(end, 0);
    bool ok = put(end.data(), end.size());
    ok = std::fclose(f_) == 0 && ok;
    f_ = nullptr;
    if (!ok) err = "write error";
    return ok;
}
