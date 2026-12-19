#pragma once

#include <algorithm>
#include <cmath>
#include <format>
#include <numeric>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "flow_network.h"

enum class Distribution { uniform, gaussian };

/**
 * @details Capacities from [min, max]. The Gaussian distribution has its mean in the middle of the range,
 * values outside the range are drawn again, so a large standard deviation gets close to uniform.
 */
struct CapacityDistribution {
    Distribution kind = Distribution::uniform;
    double min = 1;
    double max = 100;
    double standardDeviation = 10; // only for gaussian
    bool wholeNumbers = true;      // rounded, so whole and decimal number types get exactly the same capacities
};

inline void validate(const CapacityDistribution& distribution) {
    if (distribution.min < 0 || distribution.max < distribution.min)
        throw std::invalid_argument("The capacity range must be 0 <= min <= max");
    if (distribution.kind == Distribution::gaussian && !(distribution.standardDeviation > 0))
        throw std::invalid_argument("The standard deviation must be above 0");
    if (distribution.wholeNumbers && std::ceil(distribution.min) > std::floor(distribution.max))
        throw std::invalid_argument("There is no whole number between min and max");
}

inline double randomCapacity(const CapacityDistribution& distribution, std::mt19937_64& rng) {
    constexpr int maxAttempts = 100;

    if (distribution.kind == Distribution::uniform) {
        // Whole numbers are drawn as whole numbers, rounding uniform decimals would make min and max half as likely
        if (distribution.wholeNumbers) {
            std::uniform_int_distribution<long long> whole(static_cast<long long>(std::ceil(distribution.min)),
                                                           static_cast<long long>(std::floor(distribution.max)));
            return static_cast<double>(whole(rng));
        }
        return std::uniform_real_distribution<double>(distribution.min, distribution.max)(rng);
    }

    std::normal_distribution<double> normal((distribution.min + distribution.max) / 2, distribution.standardDeviation);
    double value = normal(rng);
    for (int attempt = 0; attempt < maxAttempts && (value < distribution.min || value > distribution.max); attempt++)
        value = normal(rng);
    value = std::clamp(value, distribution.min, distribution.max);
    return distribution.wholeNumbers ? std::round(value) : value;
}

/**
 * @details Network with nodes 0 ... nodes-1 and edgeCount edges between random ordered pairs of different nodes.
 * With keepZeroEdges every other pair gets an edge with capacity 0, so the graph stays full but has only
 * edgeCount usable edges (as the timing analysis asks for). Edges are listed by (from, to).
 */
inline FlowNetwork randomNetwork(int nodes, int edgeCount, const CapacityDistribution& distribution,
                                 std::mt19937_64& rng, bool keepZeroEdges = false) {
    if (nodes < 2)
        throw std::invalid_argument("A network needs at least 2 nodes");
    const int pairCount = nodes * (nodes - 1);
    if (edgeCount < 0 || edgeCount > pairCount)
        throw std::invalid_argument(std::format("{} nodes allow between 0 and {} edges", nodes, pairCount));
    validate(distribution);

    // Pair k is the k-th ordered pair (u, v) with u != v, the first edgeCount pairs after the shuffle get an edge
    std::vector<int> order(pairCount);
    std::iota(order.begin(), order.end(), 0);
    std::shuffle(order.begin(), order.end(), rng);
    std::vector<char> used(pairCount, 0);
    for (int k = 0; k < edgeCount; k++)
        used[order[k]] = 1;

    FlowNetwork network;
    for (int i = 0; i < nodes; i++)
        network.names.push_back(std::to_string(i));

    int pair = 0;
    for (int u = 0; u < nodes; u++) {
        for (int v = 0; v < nodes; v++) {
            if (u == v)
                continue;
            if (used[pair])
                network.edges.push_back({u, v, randomCapacity(distribution, rng)});
            else if (keepZeroEdges)
                network.edges.push_back({u, v, 0});
            pair++;
        }
    }
    return network;
}

/**
 * @details Command line form of a distribution, used by vaja4_bench and vaja4_stability:
 *   uniform <min> <max>
 *   gauss <min> <max> <standardDeviation>
 * Capacities are whole numbers, so the whole and decimal number implementations can be compared.
 */
inline std::optional<CapacityDistribution> parseCapacityDistribution(int count, char* arguments[]) {
    if (count < 3)
        return std::nullopt;

    CapacityDistribution distribution;
    const std::string_view kind = arguments[0];
    if (kind == "uniform" && count == 3)
        distribution.kind = Distribution::uniform;
    else if (kind == "gauss" && count == 4)
        distribution.kind = Distribution::gaussian;
    else
        return std::nullopt;

    distribution.min = std::stod(arguments[1]);
    distribution.max = std::stod(arguments[2]);
    if (distribution.kind == Distribution::gaussian)
        distribution.standardDeviation = std::stod(arguments[3]);
    validate(distribution);
    return distribution;
}
