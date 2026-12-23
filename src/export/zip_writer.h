// Minimal ZIP writer: stored entries only (MP3 does not compress), ZIP32, UTF-8 names.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

class ZipWriter
{
public:
    ZipWriter() = default;
    ~ZipWriter();
    ZipWriter(const ZipWriter&) = delete;
    ZipWriter& operator=(const ZipWriter&) = delete;

    bool open(const std::string& path, std::string& err);
    bool addFile(const std::string& nameInZip, const std::string& diskPath, std::string& err);
    bool addData(const std::string& nameInZip, const std::string& data, int64_t mtimeMs, std::string& err);
    bool close(std::string& err); // writes the central directory
    uint64_t bytes() const { return pos_; }

    static uint32_t crc32(const uint8_t* p, size_t n, uint32_t crc = 0);

private:
    struct Entry { std::string name; uint32_t crc, size, offset; uint16_t dosTime, dosDate; };
    bool put(const void* p, size_t n);
    bool header(const std::string& name, uint16_t t, uint16_t d, uint32_t crc, uint32_t size, std::string& err);

    std::FILE* f_ = nullptr;
    std::vector<Entry> entries_;
    uint64_t pos_ = 0;
};
