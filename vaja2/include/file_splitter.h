#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "shamir.h"
#include "share_format.h"

/**
 * @details Splits a file into n share files <prefix>_1.shr ... <prefix>_n.shr, any k of them restore it.
 *
 *   FileSplitter splitter(k, n, SplitMode::bytes, SuperDuper);
 *   std::vector<std::filesystem::path> shares = splitter.split("photo.jpg", "shares", "photo");
 */
class FileSplitter {
public:
    FileSplitter(uint32_t k, uint32_t n, SplitMode mode, LCG& lcg) : k(k), n(n), mode(mode), lcg(lcg) {
        checkParameters(k, n);
    }

    // Returns the paths of the written share files
    std::vector<std::filesystem::path> split(const std::string& inputPath, const std::filesystem::path& outputFolder,
                                             const std::string& prefix, const ProgressCallback& onProgress = {}) {
        progress = onProgress;
        data = readAll(inputPath);
        openShares(outputFolder, prefix);

        if (mode == SplitMode::wholeFile)
            splitWholeFile();
        else
            splitBytes();

        closeShares();
        return paths;
    }

private:
    // One output file per x, each starts with the same header except for x
    void openShares(const std::filesystem::path& outputFolder, const std::string& prefix) {
        std::filesystem::create_directories(outputFolder);
        paths.clear();
        outputs.clear();

        const uint64_t splitId = newSplitId();
        for (uint32_t x = 1; x <= n; x++) {
            paths.push_back(sharePath(outputFolder, prefix, x));
            outputs.push_back(openOutput(paths.back()));
            writeHeader(outputs.back(), {mode, k, x, data.size(), splitId});
        }
    }

    void closeShares() {
        for (size_t i = 0; i < outputs.size(); i++)
            closeOutput(outputs[i], paths[i].string());
    }

    // The whole file is one number S, each share gets one y = f(x)
    void splitWholeFile() {
        cpp_int secret;
        fromBytes(data.begin(), data.end(), secret);
        const std::vector<cpp_int> a = randomPolynomial(secret, k, lcg);

        cpp_int y;
        for (uint32_t x = 1; x <= n; x++) {
            evaluate(a, x, y);
            toBytes(y, scratch);
            writeValue<uint64_t>(outputs[x - 1], scratch.size());
            writeBytes(outputs[x - 1], scratch);
            reportProgress(x, n);
        }
    }

    // Every byte is its own secret with its own polynomial, each share gets one y per byte
    void splitBytes() {
        width = byteShareWidth();
        for (std::ofstream& out : outputs)
            writeValue<uint32_t>(out, static_cast<uint32_t>(width));

        buffers.assign(n, {});
        for (size_t start = 0; start < data.size(); start += chunkBytes) {
            const size_t end = std::min(data.size(), start + chunkBytes);
            for (size_t i = start; i < end; i++)
                splitByte(data[i]);
            flushBuffers();
            reportProgress(end, data.size());
        }
    }

    // Appends f(1) ... f(n) of a fresh polynomial with a0 = byte to the share buffers
    void splitByte(uint8_t byte) {
        // Same as randomPolynomial, but fills the existing vector instead of making a new one for every byte
        a.resize(k);
        a[0] = byte;
        for (uint32_t i = 1; i < k; i++)
            a[i] = lcg.getRandom(1, maxCoefficient);
        for (uint32_t x = 1; x <= n; x++) {
            evaluate(a, x, y);
            appendFixed(y, width, scratch, buffers[x - 1]);
        }
    }

    void flushBuffers() {
        for (uint32_t i = 0; i < n; i++) {
            writeBytes(outputs[i], buffers[i]);
            buffers[i].clear();
        }
    }

    /**
     * @details Largest y one byte can produce: f(n) with a0 = 255 and every other coefficient at its maximum.
     * Every y is written with this many bytes, so the values can be read back without separators.
     */
    size_t byteShareWidth() const {
        std::vector<cpp_int> largestA(k, cpp_int(maxCoefficient));
        largestA[0] = 255;
        cpp_int largest;
        evaluate(largestA, n, largest);
        return mp::msb(largest) / 8 + 1;
    }

    void reportProgress(uint64_t done, uint64_t total) const {
        if (progress)
            progress(total == 0 ? 1.0 : static_cast<double>(done) / static_cast<double>(total));
    }

    // Settings
    uint32_t k;
    uint32_t n;
    SplitMode mode;
    LCG& lcg;
    ProgressCallback progress;

    // The file being split and its share files, outputs[x - 1] belongs to x
    std::vector<uint8_t> data;
    std::vector<std::filesystem::path> paths;
    std::vector<std::ofstream> outputs;

    // Split by bytes: width of one y and what is waiting to be written to each share.
    // a, y and scratch are reused for every byte, so they aren't allocated again each time.
    size_t width{0};
    std::vector<std::vector<uint8_t>> buffers;
    std::vector<cpp_int> a;
    cpp_int y;
    std::vector<uint8_t> scratch;
};
