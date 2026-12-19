#pragma once

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <fstream>
#include <numeric>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// Edge as listed in the file, from and to are node indices
struct Edge {
    int from = 0;
    int to = 0;
    double capacity = 0;
};

/**
 * @details Flow network as read from the file (listing 3). Nodes can be numbers or text names
 * (primerZaZagovor2.txt), so they are kept as names, edges refer to them by index.
 * Capacities are kept as double, MaxFlow converts them to the type it works with.
 */
struct FlowNetwork {
    std::vector<std::string> names;
    std::vector<Edge> edges; // in file order, the output lists them in the same order

    int nodeCount() const { return static_cast<int>(names.size()); }

    // Index of the node with this name, -1 when there is none
    int indexOf(std::string_view name) const {
        const auto found = std::ranges::find(names, name);
        return found == names.end() ? -1 : static_cast<int>(found - names.begin());
    }
};

inline bool parseWholeNumber(std::string_view text, long long& value) {
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    return error == std::errc{} && end == text.data() + text.size();
}

// When every name is a whole number the nodes are renumbered in numeric order, so 0 ... n-1 keep their numbers
inline void sortNumericNames(FlowNetwork& network) {
    const int count = network.nodeCount();
    std::vector<long long> values(count);
    for (int i = 0; i < count; i++)
        if (!parseWholeNumber(network.names[i], values[i]))
            return;

    std::vector<int> order(count);
    std::iota(order.begin(), order.end(), 0);
    std::ranges::sort(order, {}, [&](int i) { return values[i]; });

    std::vector<int> newIndex(count);
    std::vector<std::string> names(count);
    for (int k = 0; k < count; k++) {
        newIndex[order[k]] = k;
        names[k] = std::move(network.names[order[k]]);
    }
    network.names = std::move(names);
    for (Edge& edge : network.edges) {
        edge.from = newIndex[edge.from];
        edge.to = newIndex[edge.to];
    }
}

/**
 * @details Listing 3: "nodes edges", then one "u v c" line per edge. Text names are numbered in the order
 * they first appear, numeric names by their value. Anything after the last edge is ignored.
 */
inline FlowNetwork readFlowNetwork(const std::string& path) {
    std::ifstream in(path);
    if (!in)
        throw std::runtime_error("Cannot open file: " + path);

    int nodeCount = 0;
    int edgeCount = 0;
    if (!(in >> nodeCount >> edgeCount) || nodeCount <= 0 || edgeCount < 0)
        throw std::runtime_error("Invalid number of nodes and edges in: " + path);

    FlowNetwork network;
    std::unordered_map<std::string, int> indices;
    const auto nodeIndex = [&](const std::string& name) {
        const auto [found, inserted] = indices.try_emplace(name, network.nodeCount());
        if (inserted)
            network.names.push_back(name);
        return found->second;
    };

    for (int i = 0; i < edgeCount; i++) {
        std::string from, to;
        double capacity;
        if (!(in >> from >> to >> capacity))
            throw std::runtime_error(std::format("Edge {} of {} is missing or invalid in: {}", i + 1, edgeCount, path));
        if (capacity < 0 || !std::isfinite(capacity))
            throw std::runtime_error(std::format("Invalid capacity {} on edge {} -> {} in: {}", capacity, from, to, path));
        network.edges.push_back({nodeIndex(from), nodeIndex(to), capacity});
    }

    if (network.nodeCount() > nodeCount)
        throw std::runtime_error(
            std::format("{} nodes declared, but the edges use {} in: {}", nodeCount, network.nodeCount(), path));

    sortNumericNames(network);
    return network;
}

// Writes the format of listing 3, so the network can be loaded with readFlowNetwork or vaja4_cli
inline void writeFlowNetwork(const FlowNetwork& network, const std::string& path) {
    std::ofstream out(path);
    if (!out)
        throw std::runtime_error("Cannot write file: " + path);

    out << std::format("{} {}\n", network.nodeCount(), network.edges.size());
    for (const Edge& edge : network.edges)
        out << std::format("{} {} {}\n", network.names[edge.from], network.names[edge.to], edge.capacity);
}
