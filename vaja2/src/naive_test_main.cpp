#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string_view>
#include <vector>

#include "shamir.h"

static bool parseU64(const char* text, uint64_t& out) {
    const char* end = text + std::strlen(text);
    auto [ptr, ec] = std::from_chars(text, end, out);
    return ec == std::errc{} && ptr == end;
}

struct Settings {
    uint64_t maxSecret;
    uint64_t maxA;
    uint32_t n;
    uint32_t k;
    uint64_t trials;
    uint64_t seed;
};

// |round(value) - secret| as a double, infinite when the value isn't a number any more
template <typename Real>
static double roundedError(const Real& value, const cpp_int& secret) {
    if constexpr (std::is_floating_point_v<Real>) {
        if (!std::isfinite(value))
            return INFINITY;
        return std::fabs(std::nearbyint(static_cast<double>(value)) - secret.convert_to<double>());
    } else {
        if (!mp::isfinite(value))
            return INFINITY;
        return mp::abs(mp::round(value) - secret.convert_to<Real>()).template convert_to<double>();
    }
}

// Picks k different shares at random with a partial Fisher-Yates shuffle
static std::vector<Share> pickShares(const std::vector<Share>& all, uint32_t k) {
    std::vector<uint32_t> order(all.size());
    for (uint32_t i = 0; i < order.size(); i++)
        order[i] = i;
    std::vector<Share> picked;
    for (uint32_t i = 0; i < k; i++) {
        const auto j = static_cast<uint32_t>(SuperDuper.getRandom(i, order.size() - 1));
        std::swap(order[i], order[j]);
        picked.push_back(all[order[i]]);
    }
    return picked;
}

// Listing 2 with Real numbers against listing 3, prints the results
template <typename Real>
static void runTrials(const Settings& s) {
    resetSuperDuper(s.seed);
    uint64_t naiveWrong = 0;
    uint64_t robustWrong = 0;
    double errorSum = 0;

    for (uint64_t trial = 0; trial < s.trials; trial++) {
        const cpp_int secret = SuperDuper.getRandom(0, s.maxSecret);
        const std::vector<Share> picked = pickShares(split(secret, s.k, s.n, SuperDuper, s.maxA), s.k);

        if (reconstructRobust(picked) != secret)
            robustWrong++;

        const Real naive = reconstructNaive<Real>(picked);
        if (!roundsTo(naive, secret))
            naiveWrong++;
        errorSum += roundedError(naive, secret);
    }

    const auto count = static_cast<double>(s.trials);
    std::cout << static_cast<double>(naiveWrong) / count << " " << static_cast<double>(robustWrong) / count << " "
              << errorSum / count << "\n";
}

int main(int argc, char* argv[]) {
    if (argc != 8) {
        std::cerr << "Usage: " << argv[0] << " <float|double|bf50|bf100> <maxSecret> <maxA> <n> <k> <trials> <seed>\n"
                  << "Splits <trials> random secrets from [0, maxSecret] with coefficients from [1, maxA],\n"
                  << "picks k random shares and reconstructs with listing 2 and listing 3 (integers).\n"
                  << "Listing 2 uses float, double, cpp_bin_float_50 or cpp_bin_float_100.\n"
                  << "Prints the share of wrong listing 2 results, the share of wrong listing 3 results\n"
                  << "and the average absolute error of listing 2.\n";
        return 1;
    }

    const std::string_view type = argv[1];
    if (type != "float" && type != "double" && type != "bf50" && type != "bf100") {
        std::cerr << "Unknown type '" << type << "', expected float, double, bf50 or bf100\n";
        return 1;
    }

    const char* names[] = {"maxSecret", "maxA", "n", "k", "trials", "seed"};
    uint64_t args[6];
    for (int i = 0; i < 6; i++) {
        if (!parseU64(argv[i + 2], args[i])) {
            std::cerr << "Invalid value for " << names[i] << ": '" << argv[i + 2] << "'\n";
            return 1;
        }
    }

    const auto [maxSecret, maxA, n, k, trials, seed] = args;
    // Super-Duper gives 32 bits per step
    if (maxSecret > maxCoefficient || maxA < 1 || maxA > maxCoefficient) {
        std::cerr << "maxSecret must be at most 2^32 - 1 and maxA between 1 and 2^32 - 1\n";
        return 1;
    }
    if (k < 1 || k > n || n > 0xFFFFFFFFull || trials < 1) {
        std::cerr << "k must be between 1 and n, trials at least 1\n";
        return 1;
    }

    const Settings settings{maxSecret, maxA, static_cast<uint32_t>(n), static_cast<uint32_t>(k), trials, seed};
    if (type == "float")
        runTrials<float>(settings);
    else if (type == "double")
        runTrials<double>(settings);
    else if (type == "bf50")
        runTrials<cpp_bin_float_50>(settings);
    else
        runTrials<cpp_bin_float_100>(settings);
    return 0;
}
