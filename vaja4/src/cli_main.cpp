#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

#include "flow_network.h"
#include "max_flow.h"

static int usage() {
    std::cerr << "Usage: vaja4_cli [file] [source] [sink] [bfs|dfs] [capacity type] [flow type] [epsilon]\n"
                 "  types are int, int64, float or double\n"
                 "  defaults: graf.txt, the first and the last node, bfs, int, int, 1e-6\n";
    return 1;
}

// Usage: vaja4_cli [file] [source] [sink] [bfs|dfs] [capacity type] [flow type] [epsilon]
int main(int argc, char* argv[]) {
    if (argc > 8)
        return usage();

    const std::string path = argc > 1 ? argv[1] : "graf.txt";
    const std::optional<PathSearch> search = parsePathSearch(argc > 4 ? argv[4] : "bfs");
    const std::optional<NumberType> capacityType = parseNumberType(argc > 5 ? argv[5] : "int");
    const std::optional<NumberType> flowType = parseNumberType(argc > 6 ? argv[6] : "int");
    if (!search || !capacityType || !flowType)
        return usage();

    try {
        const double epsilon = argc > 7 ? std::stod(argv[7]) : 1e-6;
        const FlowNetwork network = readFlowNetwork(path);
        if (network.nodeCount() < 2)
            throw std::runtime_error("The network needs at least 2 nodes: " + path);

        const int source = argc > 2 ? network.indexOf(argv[2]) : 0;
        const int sink = argc > 3 ? network.indexOf(argv[3]) : network.nodeCount() - 1;
        if (source < 0)
            throw std::runtime_error(std::string("Unknown node: ") + argv[2]);
        if (sink < 0)
            throw std::runtime_error(std::string("Unknown node: ") + argv[3]);

        withNumberType(*capacityType, [&](auto capacityTag) {
            withNumberType(*flowType, [&](auto flowTag) {
                using C = typename decltype(capacityTag)::type;
                using F = typename decltype(flowTag)::type;
                MaxFlow<C, F> maxFlow(network, *search, epsilon);
                printFlow(network, maxFlow.solve(source, sink));
            });
        });
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
