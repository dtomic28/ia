#include <chrono>
#include <filesystem>
#include <format>
#include <iostream>
#include <random>
#include <string>

#include "lp_generators.h"
#include "simplex.h"
#if __has_include("simplex_llm.h")
#include "simplex_llm.h"
#define HAS_SIMPLEX_LLM
#endif

// Keeps the compiler from removing a solve() whose result is never used
volatile double sink = 0;

struct Measurement {
    double microseconds;
    int pivots;
};

// Solver is Simplex (simplex.h) or llm::Simplex (simplex_llm.h), both have the same interface
template<typename Solver>
Measurement measure(const LinearProgram<double>& lp) {
    Solver solver(lp);
    const auto start = std::chrono::steady_clock::now();
    const SimplexResult<double> result = solver.solve();
    const auto end = std::chrono::steady_clock::now();
    sink = sink + result.z;
    return {std::chrono::duration<double, std::micro>(end - start).count(), solver.pivotCount()};
}

/**
 * @details Listing 5 for one size n = m: solves `repetitions` random programs and prints one line
 * "microseconds pivots" for each. The programs with the shortest and the longest time are written
 * to <outputFolder>/fastest_<n>.txt and slowest_<n>.txt.
 */
template<typename Solver>
int benchRandom(int n, int repetitions, uint64_t seed, const std::filesystem::path& outputFolder) {
    std::mt19937_64 rng(seed + static_cast<uint64_t>(n));
    std::filesystem::create_directories(outputFolder);

    LinearProgram<double> fastest, slowest;
    double fastestTime = 0, slowestTime = 0;

    for (int repetition = 0; repetition < repetitions; repetition++) {
        const LinearProgram<double> lp = randomLinearProgram<double>(n, n, rng);
        const Measurement measurement = measure<Solver>(lp);
        std::cout << std::format("{:.3f} {}\n", measurement.microseconds, measurement.pivots);

        if (repetition == 0 || measurement.microseconds < fastestTime) {
            fastestTime = measurement.microseconds;
            fastest = lp;
        }
        if (repetition == 0 || measurement.microseconds > slowestTime) {
            slowestTime = measurement.microseconds;
            slowest = lp;
        }
    }

    writeLinearProgram(fastest, (outputFolder / std::format("fastest_{}.txt", n)).string());
    writeLinearProgram(slowest, (outputFolder / std::format("slowest_{}.txt", n)).string());
    return 0;
}

// Klee-Minty cube of size n, prints one line "microseconds pivots" per repetition
template<typename Solver>
int benchKleeMinty(int n, int repetitions) {
    const LinearProgram<double> lp = kleeMinty<double>(n);
    for (int repetition = 0; repetition < repetitions; repetition++) {
        const Measurement measurement = measure<Solver>(lp);
        std::cout << std::format("{:.3f} {}\n", measurement.microseconds, measurement.pivots);
    }
    return 0;
}

template<typename Solver>
int run(const std::string& mode, char* argv[]) {
    if (mode == "random")
        return benchRandom<Solver>(std::stoi(argv[2]), std::stoi(argv[3]), std::stoull(argv[4]), argv[5]);
    return benchKleeMinty<Solver>(std::stoi(argv[2]), std::stoi(argv[3]));
}

// Usage (implementation is base for simplex.h or llm for simplex_llm.h, base when left out):
//   vaja3_bench random <n> <repetitions> <seed> <outputFolder> [implementation]
//   vaja3_bench klee <n> <repetitions> [implementation]
int main(int argc, char* argv[]) {
    const std::string mode = argc > 1 ? argv[1] : "";
    const int arguments = mode == "random" ? 6 : 4;
    const bool valid = (mode == "random" || mode == "klee") && (argc == arguments || argc == arguments + 1);
    const std::string implementation = valid && argc == arguments + 1 ? argv[arguments] : "base";

    try {
        if (valid && implementation == "base")
            return run<Simplex<double>>(mode, argv);
#ifdef HAS_SIMPLEX_LLM
        if (valid && implementation == "llm")
            return run<llm::Simplex<double>>(mode, argv);
#endif
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }

    std::cerr << "Usage:\n"
                 "  vaja3_bench random <n> <repetitions> <seed> <outputFolder> [base|llm]\n"
                 "  vaja3_bench klee <n> <repetitions> [base|llm]\n";
    return 1;
}
