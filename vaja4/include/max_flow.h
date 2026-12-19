#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <vector>

#include "flow_network.h"

enum class PathSearch {
    bfs, // breadth-first search (Edmonds-Karp), always the path with the fewest edges
    dfs, // depth-first search
};

inline constexpr std::array<const char*, 2> pathSearchNames{"bfs", "dfs"};

// Number types MaxFlow can work with, in the same order as numberTypeNames
enum class NumberType { int32, int64, float32, float64 };

inline constexpr std::array<const char*, 4> numberTypeNames{"int", "int64", "float", "double"};

inline std::optional<PathSearch> parsePathSearch(std::string_view name) {
    for (size_t i = 0; i < pathSearchNames.size(); i++)
        if (name == pathSearchNames[i])
            return static_cast<PathSearch>(i);
    return std::nullopt;
}

inline std::optional<NumberType> parseNumberType(std::string_view name) {
    for (size_t i = 0; i < numberTypeNames.size(); i++)
        if (name == numberTypeNames[i])
            return static_cast<NumberType>(i);
    return std::nullopt;
}

/**
 * @details Calls function with std::type_identity of the C++ type behind a NumberType,
 * so a choice made at run time can pick a template instantiation:
 *   withNumberType(type, [&](auto tag) { using T = typename decltype(tag)::type; ... });
 */
template<typename Function>
decltype(auto) withNumberType(NumberType type, Function&& function) {
    switch (type) {
        case NumberType::int64: return function(std::type_identity<int64_t>{});
        case NumberType::float32: return function(std::type_identity<float>{});
        case NumberType::float64: return function(std::type_identity<double>{});
        case NumberType::int32: break;
    }
    return function(std::type_identity<int32_t>{});
}

// A capacity as type T, whole number types round it to the nearest whole number and it has to fit
template<typename T>
T toNumber(double value) {
    if constexpr (std::is_integral_v<T>) {
        const double rounded = std::round(value);
        if (rounded >= std::ldexp(1.0, std::numeric_limits<T>::digits))
            throw std::out_of_range(std::format("Capacity {} does not fit in a {}-bit whole number", value, 8 * sizeof(T)));
        return static_cast<T>(rounded);
    } else {
        return static_cast<T>(value);
    }
}

template<typename F>
struct AugmentingPath {
    std::vector<int> edges; // residual edges from the source to the sink, see MaxFlow
    F amount{};             // c_f(p), the smallest residual capacity on the path
};

template<typename C, typename F>
struct MaxFlowResult {
    F maxFlow{};
    std::vector<C> capacity;               // capacity of every edge as type C, in file order
    std::vector<F> flow;                   // flow over every edge, in file order
    int augmentations = 0;                 // augmenting paths found
    std::vector<AugmentingPath<F>> paths;  // every augmenting path in order, only with recordPaths
};

/**
 * @details Ford-Fulkerson max flow (listing 1). C is the type the capacities are stored in, F the type of the flow
 * and of the residual capacity c_f(u, v) = c(u, v) - f(u, v). Augmenting paths are found with BFS (Edmonds-Karp)
 * or DFS.
 *
 * Every edge i of the network becomes two residual edges: 2i forwards with the edge's capacity and 2i+1 backwards
 * with capacity 0. Their flows are kept opposite, f(v, u) = -f(u, v), so the backward one has residual capacity
 * 0 - (-f(u, v)) = f(u, v): the flow that can be sent back (the negative flow from the PDF). The partner of
 * residual edge e is e ^ 1. A pair per edge, instead of one matrix cell per pair of nodes, keeps parallel and
 * opposite edges apart, so the flow over every edge of the file can be printed.
 *
 * With a decimal F an edge still has capacity while its residual capacity is above epsilon (rounding errors leave
 * tiny residues behind), with a whole number F while it is above 0.
 *
 *   MaxFlow<int32_t, int32_t> maxFlow(network, PathSearch::bfs);
 *   MaxFlowResult<int32_t, int32_t> result = maxFlow.solve(source, sink);
 */
template<typename C, typename F>
class MaxFlow {
public:
    MaxFlow(const FlowNetwork& network, PathSearch search, double epsilon = 0)
        : search(search),
          epsilon(std::is_floating_point_v<F> ? static_cast<F>(std::max(epsilon, 0.0)) : F{}),
          adjacency(network.nodeCount()),
          visited(network.nodeCount()),
          parentEdge(network.nodeCount(), noEdge) {
        edges.reserve(2 * network.edges.size());
        for (const Edge& edge : network.edges) {
            const C capacity = toNumber<C>(edge.capacity);
            const F limit = toNumber<F>(static_cast<double>(capacity));
            adjacency[edge.from].push_back(static_cast<int>(edges.size()));
            edges.push_back({edge.to, capacity, limit, F{}});
            adjacency[edge.to].push_back(static_cast<int>(edges.size()));
            edges.push_back({edge.from, C{}, F{}, F{}});
        }
    }

    // Listing 1, with recordPaths every augmenting path is kept as well (for showing the partial solutions)
    MaxFlowResult<C, F> solve(int source, int sink, bool recordPaths = false) {
        const int nodeCount = static_cast<int>(adjacency.size());
        if (source < 0 || source >= nodeCount || sink < 0 || sink >= nodeCount)
            throw std::invalid_argument("The source or the sink is not a node of the network");
        if (source == sink)
            throw std::invalid_argument("The source and the sink must be different nodes");

        for (ResidualEdge& edge : edges)
            edge.flow = F{};

        MaxFlowResult<C, F> result;
        std::vector<int> path;
        while (findPath(source, sink)) {
            tracePath(source, sink, path);
            const F amount = bottleneck(path);
            for (int e : path) {
                edges[e].flow += amount;
                edges[e ^ 1].flow -= amount;
            }
            result.maxFlow += amount;
            result.augmentations++;
            if (recordPaths)
                result.paths.push_back({path, amount});
        }

        result.capacity.reserve(edges.size() / 2);
        result.flow.reserve(edges.size() / 2);
        for (size_t e = 0; e < edges.size(); e += 2) {
            result.capacity.push_back(edges[e].capacity);
            result.flow.push_back(edges[e].flow);
        }
        return result;
    }

private:
    static constexpr int noEdge = -1;

    struct ResidualEdge {
        int to;
        C capacity; // as stored, 0 for backward edges
        F limit;    // the capacity as F, c(u, v) in the residual capacity
        F flow;
    };

    const PathSearch search;
    const F epsilon;
    std::vector<ResidualEdge> edges;
    std::vector<std::vector<int>> adjacency; // residual edges leaving each node
    std::vector<char> visited;               // color[v] != WHITE in listing 2
    std::vector<int> parentEdge;             // residual edge the search reached each node through
    std::vector<int> pending;                // queue of nodes for BFS, stack of residual edges for DFS

    F residual(int e) const { return edges[e].limit - edges[e].flow; }

    // Listing 2: only edges with free capacity can be part of an augmenting path
    bool hasCapacity(int e) const { return residual(e) > epsilon; }

    // Start of residual edge e, its partner points the other way
    int from(int e) const { return edges[e ^ 1].to; }

    bool findPath(int source, int sink) {
        std::ranges::fill(visited, 0);
        return search == PathSearch::bfs ? breadthFirst(source, sink) : depthFirst(source, sink);
    }

    // Queue of nodes: a node is marked when it is first reached, so its path from the source has the fewest edges
    bool breadthFirst(int source, int sink) {
        pending.assign(1, source);
        visited[source] = 1;
        for (size_t head = 0; head < pending.size(); head++) {
            for (int e : adjacency[pending[head]]) {
                const int v = edges[e].to;
                if (visited[v] || !hasCapacity(e))
                    continue;
                visited[v] = 1;
                parentEdge[v] = e;
                if (v == sink)
                    return true;
                pending.push_back(v);
            }
        }
        return false;
    }

    /**
     * @details Stack of residual edges: a node is marked when its edge is taken off the stack, so the search always
     * goes on from the node it reached last, the same order as a recursive DFS.
     */
    bool depthFirst(int source, int sink) {
        pending.clear();
        visited[source] = 1;
        pushEdges(source);
        while (!pending.empty()) {
            const int e = pending.back();
            pending.pop_back();
            const int v = edges[e].to;
            if (visited[v])
                continue;
            visited[v] = 1;
            parentEdge[v] = e;
            if (v == sink)
                return true;
            pushEdges(v);
        }
        return false;
    }

    // Pushed in reverse, so the first edge of the node is followed first
    void pushEdges(int u) {
        for (auto e = adjacency[u].rbegin(); e != adjacency[u].rend(); ++e)
            if (!visited[edges[*e].to] && hasCapacity(*e))
                pending.push_back(*e);
    }

    // Follows the parents back from the sink, the path ends up in order from the source to the sink
    void tracePath(int source, int sink, std::vector<int>& path) const {
        path.clear();
        for (int v = sink; v != source; v = from(parentEdge[v]))
            path.push_back(parentEdge[v]);
        std::ranges::reverse(path);
    }

    // c_f(p), the smallest residual capacity on the path
    F bottleneck(const std::vector<int>& path) const {
        F amount = residual(path.front());
        for (int e : path)
            amount = std::min(amount, residual(e));
        return amount;
    }
};

// Listing 4: "(u, v) [flow/capacity]" for every edge in file order, then the maximum flow
template<typename C, typename F>
void printFlow(const FlowNetwork& network, const MaxFlowResult<C, F>& result, std::ostream& out = std::cout) {
    for (size_t i = 0; i < network.edges.size(); i++) {
        const Edge& edge = network.edges[i];
        out << std::format("({}, {}) [{}/{}]\n", network.names[edge.from], network.names[edge.to], result.flow[i],
                           result.capacity[i]);
    }
    out << std::format("\nmaks. tok: {}\n", result.maxFlow);
}
