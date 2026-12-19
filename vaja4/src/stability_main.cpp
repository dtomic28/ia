#include <cstdint>
#include <format>
#include <iostream>
#include <optional>
#include <random>
#include <string>

#include "graph_generators.h"
#include "max_flow.h"

template<typename T>
static MaxFlowResult<T, T> solveAs(const FlowNetwork& network, PathSearch search, double epsilon, int sink) {
    MaxFlow<T, T> maxFlow(network, search, epsilon);
    return maxFlow.solve(0, sink);
}

/**
 * @details Numerical stability: the same random networks solved with int64 (exact, the reference, 64 bits so large
 * capacities don't overflow it), float and double. Capacities are whole numbers (rounded as the PDF asks),
 * so every type starts from exactly the same network. Source is node 0, sink the last node.
 * Prints one line per network, decimal numbers with all their digits:
 *   int64Flow floatFlow doubleFlow int64Augmentations floatAugmentations doubleAugmentations
 */
static int compare(int nodes, int edges, int repetitions, uint64_t seed, PathSearch search, double epsilon,
                   const CapacityDistribution& capacities) {
    std::mt19937_64 rng(seed + static_cast<uint64_t>(nodes) * 1000003 + static_cast<uint64_t>(edges));

    for (int repetition = 0; repetition < repetitions; repetition++) {
        const FlowNetwork network = randomNetwork(nodes, edges, capacities, rng);
        const auto exact = solveAs<int64_t>(network, search, epsilon, nodes - 1);
        const auto single = solveAs<float>(network, search, epsilon, nodes - 1);
        const auto twice = solveAs<double>(network, search, epsilon, nodes - 1);
        std::cout << std::format("{} {} {} {} {} {}\n", exact.maxFlow, single.maxFlow, twice.maxFlow,
                                 exact.augmentations, single.augmentations, twice.augmentations);
    }
    return 0;
}

// Usage (full is nodes * (nodes - 1) edges, the full graph):
//   vaja4_stability <nodes> <edges|full> <repetitions> <seed> <bfs|dfs> <epsilon> uniform <min> <max>
//   vaja4_stability <nodes> <edges|full> <repetitions> <seed> <bfs|dfs> <epsilon> gauss <min> <max> <deviation>
int main(int argc, char* argv[]) {
    try {
        if (argc >= 8) {
            const int nodes = std::stoi(argv[1]);
            const int edges = std::string(argv[2]) == "full" ? nodes * (nodes - 1) : std::stoi(argv[2]);
            const int repetitions = std::stoi(argv[3]);
            const uint64_t seed = std::stoull(argv[4]);
            const std::optional<PathSearch> search = parsePathSearch(argv[5]);
            const double epsilon = std::stod(argv[6]);
            const std::optional<CapacityDistribution> capacities = parseCapacityDistribution(argc - 7, argv + 7);
            if (search && capacities)
                return compare(nodes, edges, repetitions, seed, *search, epsilon, *capacities);
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }

    std::cerr << "Usage:\n"
                 "  vaja4_stability <nodes> <edges|full> <repetitions> <seed> <bfs|dfs> <epsilon> uniform <min> <max>\n"
                 "  vaja4_stability <nodes> <edges|full> <repetitions> <seed> <bfs|dfs> <epsilon> gauss <min> <max> "
                 "<deviation>\n";
    return 1;
}
