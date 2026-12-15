#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "file_joiner.h"
#include "file_splitter.h"

static bool parseU64(const char* text, uint64_t& out) {
    const char* end = text + std::strlen(text);
    auto [ptr, ec] = std::from_chars(text, end, out);
    return ec == std::errc{} && ptr == end;
}

template <typename Function>
static double measureMilliseconds(Function&& function) {
    const auto start = std::chrono::steady_clock::now();
    function();
    const auto end = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::milli>(end - start).count();
}

int main(int argc, char* argv[]) {
    if (argc != 7) {
        std::cerr << "Usage: " << argv[0] << " <whole|bytes> <size> <n> <k> <files> <seed>\n"
                  << "Splits <files> random files of <size> bytes into n shares and reconstructs each from k of them.\n"
                  << "Prints the average split time and the average reconstruction time in milliseconds.\n";
        return 1;
    }

    const std::string_view modeName = argv[1];
    if (modeName != "whole" && modeName != "bytes") {
        std::cerr << "Unknown mode '" << modeName << "', expected whole or bytes\n";
        return 1;
    }
    const SplitMode mode = modeName == "whole" ? SplitMode::wholeFile : SplitMode::bytes;

    const char* names[] = {"size", "n", "k", "files", "seed"};
    uint64_t args[5];
    for (int i = 0; i < 5; i++) {
        if (!parseU64(argv[i + 2], args[i])) {
            std::cerr << "Invalid value for " << names[i] << ": '" << argv[i + 2] << "'\n";
            return 1;
        }
    }

    const auto [size, n, k, files, seed] = args;
    if (k < 1 || k > n || n > 0xFFFFFFFFull) {
        std::cerr << "k must be between 1 and n\n";
        return 1;
    }
    if (files < 1) {
        std::cerr << "files must be at least 1\n";
        return 1;
    }

    const std::filesystem::path folder = std::filesystem::temp_directory_path() /
                                         ("vaja2_bench_" + std::to_string(std::chrono::steady_clock::now()
                                                                              .time_since_epoch().count()));
    std::filesystem::create_directories(folder);
    const std::string inputPath = (folder / "input.bin").string();
    const std::string outputPath = (folder / "output.bin").string();

    // The file contents and the coefficients come from separate generators
    LCG contents{1ull << 32, 69069, 1, seed + 1};
    resetSuperDuper(seed);

    double splitSum = 0;
    double reconstructSum = 0;
    int exitCode = 0;
    try {
        for (uint64_t file = 0; file < files; file++) {
            std::vector<char> data(size);
            for (char& byte : data)
                byte = static_cast<char>(contents.calculateNextR() >> 24);
            std::ofstream(inputPath, std::ios::binary).write(data.data(), static_cast<std::streamsize>(size));

            std::vector<std::filesystem::path> shares;
            splitSum += measureMilliseconds([&] {
                FileSplitter splitter(static_cast<uint32_t>(k), static_cast<uint32_t>(n), mode, SuperDuper);
                shares = splitter.split(inputPath, folder, "share");
            });

            // The last k shares, so the x values aren't always 1 ... k
            std::vector<std::string> used;
            for (uint64_t x = n - k; x < n; x++)
                used.push_back(shares[x].string());
            reconstructSum += measureMilliseconds([&] { FileJoiner().join(used, outputPath); });

            if (readAll(outputPath) != readAll(inputPath))
                throw std::runtime_error("reconstructed file differs from the original");
        }
        std::cout << splitSum / static_cast<double>(files) << " " << reconstructSum / static_cast<double>(files) << "\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << "\n";
        exitCode = 1;
    }

    std::filesystem::remove_all(folder);
    return exitCode;
}
