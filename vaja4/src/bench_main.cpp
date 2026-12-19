#include <chrono>
#include <cstdint>
#include <format>
#include <iostream>
#include <optional>
#include <random>
#include <string>

#include "graph_generators.h"
#include "max_flow.h"

// Keeps the compiler from removing a solve() whose result is never used
volatile int64_t keep = 0;

/**
 * @details Timing with whole numbers (int capacities and flow), as the analysis asks for: `repetitions` random
 * networks with `nodes` nodes, where every ordered pair of nodes has an edge, `edges` of them with a random
 * capacity and the rest with capacity 0. The source is node 0, the sink the last node.
 * Prints one line "microseconds augmentations maxFlow" per network.
 * The networks depend only on the seed, the size and the distribution, so BFS and DFS get the same ones.
 */
static int bench(int nodes, int edges, int repetitions, uint64_t seed, PathSearch search,
                 const CapacityDistribution& capacities) {
    std::mt19937_64 rng(seed + static_cast<uint64_t>(nodes) * 1000003 + static_cast<uint64_t>(edges));

    for (int repetition = 0; repetition < repetitions; repetition++) {
        const FlowNetwork network = randomNetwork(nodes, edges, capacities, rng, true);
        MaxFlow<int32_t, int32_t> maxFlow(network, search);

        const auto start = std::chrono::steady_clock::now();
        const MaxFlowResult<int32_t, int32_t> result = maxFlow.solve(0, nodes - 1);
        const auto end = std::chrono::steady_clock::now();

        keep = keep + result.maxFlow;
        const double microseconds = std::chrono::duration<double, std::micro>(end - start).count();
        std::cout << std::format("{:.3f} {} {}\n", microseconds, result.augmentations, result.maxFlow);
    }
    return 0;
}

// Usage (full is nodes * (nodes - 1) edges, the full graph):
//   vaja4_bench <nodes> <edges|full> <repetitions> <seed> <bfs|dfs> uniform <min> <max>
//   vaja4_bench <nodes> <edges|full> <repetitions> <seed> <bfs|dfs> gauss <min> <max> <standardDeviation>
int main(int argc, char* argv[]) {
    try {
        if (argc >= 7) {
            const int nodes = std::stoi(argv[1]);
            const int edges = std::string(argv[2]) == "full" ? nodes * (nodes - 1) : std::stoi(argv[2]);
            const int repetitions = std::stoi(argv[3]);
            const uint64_t seed = std::stoull(argv[4]);
            const std::optional<PathSearch> search = parsePathSearch(argv[5]);
            const std::optional<CapacityDistribution> capacities = parseCapacityDistribution(argc - 6, argv + 6);
            if (search && capacities)
                return bench(nodes, edges, repetitions, seed, *search, *capacities);
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }

    std::cerr << "Usage:\n"
                 "  vaja4_bench <nodes> <edges|full> <repetitions> <seed> <bfs|dfs> uniform <min> <max>\n"
                 "  vaja4_bench <nodes> <edges|full> <repetitions> <seed> <bfs|dfs> gauss <min> <max> <deviation>\n";
    return 1;
}
