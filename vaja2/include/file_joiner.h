#pragma once

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

#include "shamir.h"
#include "share_format.h"

/**
 * @details Reconstructs the original file from share files with listing 3.
 * Only the first k files are used, the rest would give the same result.
 *
 *   FileJoiner joiner;
 *   joiner.join({"shares/photo_1.shr", "shares/photo_4.shr", "shares/photo_5.shr"}, "photo.jpg");
 */
class FileJoiner {
public:
    void join(const std::vector<std::string>& sharePaths, const std::string& outputPath,
              const ProgressCallback& onProgress = {}) {
        progress = onProgress;
        openShares(sharePaths);
        checkShares();
        prepareWeights();

        out = openOutput(outputPath);
        if (header().mode == SplitMode::wholeFile)
            joinWholeFile();
        else
            joinBytes();
        closeOutput(out, outputPath);
    }

private:
    struct OpenShare {
        std::string path;
        ShareHeader header;
        std::ifstream in;
    };

    void openShares(const std::vector<std::string>& sharePaths) {
        if (sharePaths.empty())
            throw std::invalid_argument("no share files given");

        shares.clear();
        for (const std::string& path : sharePaths) {
            std::ifstream in = openInput(path);
            const ShareHeader shareHeader = readHeader(in, path);
            shares.push_back({path, shareHeader, std::move(in)});
        }
    }

    // All shares must come from the same split and there must be at least k of them
    void checkShares() {
        for (const OpenShare& share : shares) {
            const ShareHeader& other = share.header;
            if (other.splitId != header().splitId || other.mode != header().mode || other.k != header().k ||
                other.fileSize != header().fileSize)
                throw std::runtime_error(share.path + " belongs to a different split than " + shares.front().path);
        }

        const uint32_t k = header().k;
        if (shares.size() < k)
            throw std::runtime_error("this split needs " + std::to_string(k) + " shares, only " +
                                     std::to_string(shares.size()) + " given");
        shares.resize(k);
    }

    // The parts of listing 3 that only depend on x, the same for every secret in the file
    void prepareWeights() {
        std::vector<uint32_t> xs;
        for (const OpenShare& share : shares)
            xs.push_back(share.header.x);
        weights = robustWeights(xs);
        ys.assign(shares.size(), 0);
    }

    // Listing 3 on the values in ys
    bool combineYs() {
        return combine(weights, [this](size_t j) -> const cpp_int& { return ys[j]; }, secret, remainder);
    }

    // Each share holds one y, combined they give the whole file as one number
    void joinWholeFile() {
        for (size_t j = 0; j < shares.size(); j++) {
            readWholeY(shares[j], ys[j]);
            reportProgress(j + 1, 2 * shares.size());    // reading is the first half of the work
        }

        if (!combineYs() || secret < 0)
            throw std::runtime_error("the shares don't belong together");

        std::vector<uint8_t> bytes;
        toBytes(secret, bytes);
        if (bytes.size() > header().fileSize)
            throw std::runtime_error("the shares don't belong together");

        // Leading zero bytes of the file are not part of the number
        for (uint64_t i = bytes.size(); i < header().fileSize; i++)
            out.put(0);
        writeBytes(out, bytes);
        reportProgress(1, 1);
    }

    static void readWholeY(OpenShare& share, cpp_int& y) {
        std::vector<uint8_t> bytes(readValue<uint64_t>(share.in));
        if (!readBytes(share.in, bytes))
            throw std::runtime_error(share.path + " is truncated");
        fromBytes(bytes.begin(), bytes.end(), y);
    }

    // Each share holds one y per byte, the file is rebuilt a chunk at a time
    void joinBytes() {
        readWidth();
        chunks.assign(shares.size(), {});

        const uint64_t fileSize = header().fileSize;
        for (uint64_t start = 0; start < fileSize; start += chunkBytes) {
            const uint64_t count = std::min<uint64_t>(chunkBytes, fileSize - start);
            readChunks(count);

            result.clear();
            for (uint64_t i = 0; i < count; i++)
                result.push_back(joinByte(i, start + i));
            writeBytes(out, result);
            reportProgress(start + count, fileSize);
        }
    }

    // Every share stores the width of its values, they all have to agree
    void readWidth() {
        width = readValue<uint32_t>(shares.front().in);
        for (size_t j = 1; j < shares.size(); j++)
            if (readValue<uint32_t>(shares[j].in) != width)
                throw std::runtime_error("the shares don't belong together");
        if (width == 0)
            throw std::runtime_error("the shares don't belong together");
    }

    // The next count values of every share
    void readChunks(uint64_t count) {
        for (size_t j = 0; j < shares.size(); j++) {
            chunks[j].resize(count * width);
            if (!readBytes(shares[j].in, chunks[j]))
                throw std::runtime_error(shares[j].path + " is truncated");
        }
    }

    // Byte number index of the current chunk, position is only for the error message
    uint8_t joinByte(uint64_t index, uint64_t position) {
        for (size_t j = 0; j < shares.size(); j++) {
            const auto begin = chunks[j].begin() + static_cast<std::ptrdiff_t>(index * width);
            fromBytes(begin, begin + width, ys[j]);
        }
        if (!combineYs() || secret < 0 || secret > 255)
            throw std::runtime_error("the shares don't belong together (byte " + std::to_string(position) + ")");
        return static_cast<uint8_t>(secret);
    }

    void reportProgress(uint64_t done, uint64_t total) const {
        if (progress)
            progress(total == 0 ? 1.0 : static_cast<double>(done) / static_cast<double>(total));
    }

    // Header of the first share, checkShares makes sure the others match it
    const ShareHeader& header() const { return shares.front().header; }

    ProgressCallback progress;
    std::vector<OpenShare> shares;
    std::ofstream out;

    // Listing 3: weights from the x values, the current y of every share and the result
    RobustWeights weights;
    std::vector<cpp_int> ys;
    cpp_int secret;
    cpp_int remainder;

    // Split by bytes: width of one y, the current chunk of every share and the rebuilt bytes
    uint32_t width{0};
    std::vector<std::vector<uint8_t>> chunks;
    std::vector<uint8_t> result;
};
