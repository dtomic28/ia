#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#include "bin_helpers.h"

/**
 * A share file holds one share of a whole file, the header numbers are in the computer's own byte order:
 *
 *   u8  mode          0 = whole file is one secret, 1 = every byte is its own secret
 *   u32 k             shares needed to reconstruct
 *   u32 x             the share's x
 *   u64 fileSize      bytes in the original file, a big number loses its leading zero bytes
 *   u64 splitId       same in all shares of one split, so shares of different splits aren't mixed
 *
 * whole: u64 length, then y as a big-endian number of length bytes
 * bytes: u32 width,  then fileSize values y(1) y(2) ..., each a big-endian number of width bytes
 */
enum class SplitMode : uint8_t {
    wholeFile = 0,
    bytes = 1,
};

inline const char* toString(SplitMode mode) {
    return mode == SplitMode::wholeFile ? "whole file" : "by bytes";
}

inline constexpr const char* shareExtension = ".shr";

// How many bytes of the file are processed between progress reports and buffer flushes
inline constexpr size_t chunkBytes = 1 << 16;

using ProgressCallback = std::function<void(double)>;

struct ShareHeader {
    SplitMode mode{SplitMode::wholeFile};
    uint32_t k{0};
    uint32_t x{0};
    uint64_t fileSize{0};
    uint64_t splitId{0};
};

// Only has to differ between splits, it is not secret, so the clock is enough
inline uint64_t newSplitId() {
    static uint64_t counter = 0;
    const auto now = static_cast<uint64_t>(std::chrono::system_clock::now().time_since_epoch().count());
    return now * 0x9E3779B97F4A7C15ull + ++counter;
}

// ---------------------------------------------------------------- reading and writing

// Writes the bytes of value as they are in memory, in the computer's own byte order
template <typename T>
inline void writeValue(std::ostream& out, T value) {
    out.write(reinterpret_cast<const char*>(&value), sizeof(T));
}

template <typename T>
inline T readValue(std::istream& in) {
    T value{};
    if (!in.read(reinterpret_cast<char*>(&value), sizeof(T)))
        throw std::runtime_error("share file is truncated");
    return value;
}

inline void writeBytes(std::ostream& out, const std::vector<uint8_t>& bytes) {
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

// Fills bytes completely, fails if the stream ends first
inline bool readBytes(std::istream& in, std::vector<uint8_t>& bytes) {
    return static_cast<bool>(in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())));
}

inline void writeHeader(std::ostream& out, const ShareHeader& header) {
    writeValue<uint8_t>(out, static_cast<uint8_t>(header.mode));
    writeValue<uint32_t>(out, header.k);
    writeValue<uint32_t>(out, header.x);
    writeValue<uint64_t>(out, header.fileSize);
    writeValue<uint64_t>(out, header.splitId);
}

inline ShareHeader readHeader(std::istream& in, const std::string& path) {
    ShareHeader header;
    const auto mode = readValue<uint8_t>(in);
    header.mode = static_cast<SplitMode>(mode);
    header.k = readValue<uint32_t>(in);
    header.x = readValue<uint32_t>(in);
    header.fileSize = readValue<uint64_t>(in);
    header.splitId = readValue<uint64_t>(in);

    // Values a real share can't have, most other files fail here
    if (mode > 1 || header.k == 0 || header.x == 0)
        throw std::runtime_error(path + " is not a share file");
    return header;
}

// ---------------------------------------------------------------- numbers <-> bytes

// Big-endian bytes, most significant first, of a non-negative number. Zero gives no bytes.
inline void toBytes(const cpp_int& value, std::vector<uint8_t>& bytes) {
    bytes.clear();
    if (value != 0)
        mp::export_bits(value, std::back_inserter(bytes), 8);
}

// The reverse of toBytes
template <typename Iterator>
inline void fromBytes(Iterator begin, Iterator end, cpp_int& value) {
    value = 0;
    if (begin != end)
        mp::import_bits(value, begin, end, 8);
}

// Appends value to out as exactly width big-endian bytes
inline void appendFixed(const cpp_int& value, size_t width, std::vector<uint8_t>& scratch, std::vector<uint8_t>& out) {
    toBytes(value, scratch);
    if (scratch.size() > width)
        throw std::logic_error("share value does not fit its width");
    out.insert(out.end(), width - scratch.size(), 0);
    out.insert(out.end(), scratch.begin(), scratch.end());
}

// ---------------------------------------------------------------- files

inline std::vector<uint8_t> readAll(const std::string& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in)
        throw std::runtime_error("could not open " + path);
    std::vector<uint8_t> bytes(static_cast<size_t>(in.tellg()));
    in.seekg(0);
    if (!readBytes(in, bytes))
        throw std::runtime_error("could not read " + path);
    return bytes;
}

inline std::ofstream openOutput(const std::filesystem::path& path) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        throw std::runtime_error("could not create " + path.string());
    return out;
}

inline std::ifstream openInput(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error("could not open " + path);
    return in;
}

// Closes the file and reports a failed write, which a destructor would ignore
inline void closeOutput(std::ofstream& out, const std::string& path) {
    out.close();
    if (!out)
        throw std::runtime_error("could not write " + path);
}

// <folder>/<prefix>_<x>.shr
inline std::filesystem::path sharePath(const std::filesystem::path& folder, const std::string& prefix, uint32_t x) {
    return folder / (prefix + "_" + std::to_string(x) + shareExtension);
}
