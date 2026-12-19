#define IMGUI_DEFINE_MATH_OPERATORS

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <numbers>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <nfd.h>

#include "flow_network.h"
#include "graph_generators.h"
#include "max_flow.h"

inline constexpr size_t pathSize = 1024;
inline constexpr int maxGeneratedNodes = 200;
inline constexpr int maxLabeledEdges = 300; // with more edges the labels would cover the whole graph
inline constexpr float minNodeRadius = 16.0f;
inline constexpr ImVec4 errorColor{1.0f, 0.4f, 0.4f, 1.0f};

inline constexpr ImU32 backgroundColor = IM_COL32(22, 24, 30, 255);
inline constexpr ImU32 edgeColor = IM_COL32(150, 150, 160, 255);          // before solving
inline constexpr ImU32 emptyEdgeColor = IM_COL32(85, 85, 95, 255);        // no flow
inline constexpr ImU32 flowEdgeColor = IM_COL32(90, 160, 240, 255);       // some flow, capacity left
inline constexpr ImU32 fullEdgeColor = IM_COL32(230, 90, 80, 255);        // saturated, no capacity left
inline constexpr ImU32 forwardPathColor = IM_COL32(250, 210, 60, 255);    // augmenting path, edge used forwards
inline constexpr ImU32 backwardPathColor = IM_COL32(220, 100, 220, 255);  // augmenting path, flow sent back
inline constexpr ImU32 nodeColor = IM_COL32(60, 70, 90, 255);
inline constexpr ImU32 sourceColor = IM_COL32(50, 140, 70, 255);
inline constexpr ImU32 sinkColor = IM_COL32(170, 60, 60, 255);
inline constexpr ImU32 textColor = IM_COL32(235, 235, 240, 255);
inline constexpr ImU32 labelBackgroundColor = IM_COL32(22, 24, 30, 210);

template <typename Function>
static double measureMicroseconds(Function&& function) {
    const auto start = std::chrono::steady_clock::now();
    function();
    const auto end = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::micro>(end - start).count();
}

static std::string absolutePath(const std::string& path) {
    std::error_code error;
    const std::filesystem::path absolute = std::filesystem::absolute(path, error);
    return error ? path : absolute.string();
}

// Whole numbers as they are, others with 4 significant digits, short enough for the graph
static std::string shortNumber(double value) {
    value += 0.0; // -0 becomes 0
    if (value == std::round(value) && std::abs(value) < 1e15)
        return std::format("{:.0f}", value);
    return std::format("{:.4g}", value);
}

static const nfdu8filteritem_t networkFilter{"Networks", "txt"};

// Text field for a path with a "..." button that opens the native "Open file" dialog
static void drawPathInput(const char* label, char* path, size_t size) {
    ImGui::PushID(label);
    const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
    const float buttonWidth = ImGui::GetFrameHeight() * 1.5f;

    ImGui::SetNextItemWidth(ImGui::CalcItemWidth() - buttonWidth - spacing);
    ImGui::InputText("##path", path, size);
    if (ImGui::BeginItemTooltip()) {
        ImGui::TextUnformatted(absolutePath(path).c_str());
        ImGui::EndTooltip();
    }

    ImGui::SameLine(0, spacing);
    if (ImGui::Button("...", {buttonWidth, 0})) {
        // Starts in the working directory, that is where relative paths end up
        const std::string startFolder = std::filesystem::current_path().string();
        nfdu8char_t* chosen = nullptr;
        const nfdresult_t result = NFD_OpenDialogU8(&chosen, &networkFilter, 1, startFolder.c_str());
        if (result == NFD_OKAY) {
            std::snprintf(path, size, "%s", chosen);
            NFD_FreePathU8(chosen);
        } else if (result == NFD_ERROR) {
            std::fprintf(stderr, "File dialog error: %s\n", NFD_GetError());
        }
    }

    ImGui::SameLine(0, spacing);
    ImGui::TextUnformatted(label);
    ImGui::PopID();
}

// Native "Save file" dialog, empty when cancelled
static std::string pickSavePath(const char* defaultName) {
    const std::string startFolder = std::filesystem::current_path().string();
    nfdu8char_t* chosen = nullptr;
    const nfdresult_t result = NFD_SaveDialogU8(&chosen, &networkFilter, 1, startFolder.c_str(), defaultName);
    if (result == NFD_ERROR)
        std::fprintf(stderr, "File dialog error: %s\n", NFD_GetError());
    if (result != NFD_OKAY)
        return {};
    std::string path = chosen;
    NFD_FreePathU8(chosen);
    return path;
}

struct Step {
    std::vector<int> edges; // residual edges of the augmenting path, 2i is edge i forwards, 2i+1 backwards
    double amount;          // c_f(p)
};

// One solve, converted to double so it can be drawn whatever types it was computed with
struct Solution {
    PathSearch search{PathSearch::bfs};
    NumberType capacityType{NumberType::int32};
    NumberType flowType{NumberType::int32};
    double epsilon{0};
    std::vector<double> capacity; // as type C, so rounded for whole number types
    std::vector<double> flow;
    std::string maxFlow;          // printed as type F, with all its digits
    int augmentations{0};
    double microseconds{0};
    std::vector<Step> steps;
    std::string output;           // the same text as vaja4_cli prints
};

template <typename C, typename F>
static Solution solveAs(const FlowNetwork& network, PathSearch search, double epsilon, int source, int sink) {
    MaxFlow<C, F> maxFlow(network, search, epsilon);
    MaxFlowResult<C, F> result;
    // Timed without keeping the paths, keeping them copies every path
    const double time = measureMicroseconds([&] { result = maxFlow.solve(source, sink); });
    result = maxFlow.solve(source, sink, true);

    Solution solution;
    solution.search = search;
    solution.epsilon = epsilon;
    solution.capacity.assign(result.capacity.begin(), result.capacity.end());
    solution.flow.assign(result.flow.begin(), result.flow.end());
    solution.maxFlow = std::format("{}", result.maxFlow);
    solution.augmentations = result.augmentations;
    solution.microseconds = time;
    for (AugmentingPath<F>& path : result.paths)
        solution.steps.push_back({std::move(path.edges), static_cast<double>(path.amount)});

    std::ostringstream output;
    printFlow(network, result, output);
    solution.output = output.str();
    return solution;
}

// "s -> u -> t" for the residual edges of a path
static std::string pathText(const FlowNetwork& network, const std::vector<int>& path) {
    const auto start = [&](int e) { return e % 2 == 0 ? network.edges[e / 2].from : network.edges[e / 2].to; };
    const auto end = [&](int e) { return e % 2 == 0 ? network.edges[e / 2].to : network.edges[e / 2].from; };
    std::string text = network.names[start(path.front())];
    for (int e : path)
        text += " -> " + network.names[end(e)];
    return text;
}

struct State {
    char path[pathSize]{"graf.txt"};
    std::string description; // where the network came from
    std::string error;
    FlowNetwork network;
    std::vector<char> hasReverse; // edge i has an edge going the other way, the two are drawn a little apart

    uint64_t seed{0};
    int randomNodes{8};
    int randomEdges{20};
    CapacityDistribution capacities;

    int source{0};
    int sink{0};
    int search{static_cast<int>(PathSearch::bfs)};
    int capacityType{static_cast<int>(NumberType::int32)};
    int flowType{static_cast<int>(NumberType::int32)};
    double epsilon{1e-6};
    std::optional<Solution> solution;

    // Partial solutions: the flow after the first `step` augmenting paths
    bool showSteps{false};
    int step{0};
    int cachedStep{-1};
    std::vector<double> cachedFlow;

    std::vector<ImVec2> positions; // node centres in [0, 1] x [0, 1]
    bool circle{false};
    bool showLabels{true};
    bool hideZeroEdges{true};
    int dragged{-1};
};

/**
 * @details Columns by the BFS distance from the source over edges with capacity, so the flow goes from left
 * to right. Nodes the source can't reach get the column after the others, the sink always the last one.
 */
static std::vector<ImVec2> layeredLayout(const FlowNetwork& network, int source, int sink) {
    const int nodeCount = network.nodeCount();
    std::vector<std::vector<int>> next(nodeCount);
    for (const Edge& edge : network.edges)
        if (edge.capacity > 0)
            next[edge.from].push_back(edge.to);

    std::vector<int> column(nodeCount, -1);
    std::vector<int> pending{source};
    column[source] = 0;
    for (size_t head = 0; head < pending.size(); head++)
        for (int v : next[pending[head]])
            if (column[v] < 0) {
                column[v] = column[pending[head]] + 1;
                pending.push_back(v);
            }

    int last = 0;
    for (int i = 0; i < nodeCount; i++)
        if (i != sink)
            last = std::max(last, column[i]);
    bool unreachable = false;
    for (int i = 0; i < nodeCount; i++)
        if (i != sink && column[i] < 0) {
            column[i] = last + 1;
            unreachable = true;
        }
    column[sink] = last + (unreachable ? 2 : 1);

    const int columns = column[sink] + 1;
    std::vector<int> rows(columns, 0);
    for (int i = 0; i < nodeCount; i++)
        rows[column[i]]++;

    std::vector<int> row(columns, 0);
    std::vector<ImVec2> positions(nodeCount);
    for (int i = 0; i < nodeCount; i++) {
        const float x = static_cast<float>(column[i]) / static_cast<float>(columns - 1);
        const float y = static_cast<float>(++row[column[i]]) / static_cast<float>(rows[column[i]] + 1);
        positions[i] = {x, y};
    }
    return positions;
}

// Nodes on a circle, in order clockwise from the left
static std::vector<ImVec2> circleLayout(int count) {
    std::vector<ImVec2> positions(count);
    for (int i = 0; i < count; i++) {
        const double angle = std::numbers::pi + 2 * std::numbers::pi * i / count;
        positions[i] = {static_cast<float>(0.5 + 0.5 * std::cos(angle)), static_cast<float>(0.5 + 0.5 * std::sin(angle))};
    }
    return positions;
}

static void resetLayout(State& state) {
    state.dragged = -1;
    if (state.network.nodeCount() == 0)
        state.positions.clear();
    else if (state.circle)
        state.positions = circleLayout(state.network.nodeCount());
    else
        state.positions = layeredLayout(state.network, state.source, state.sink);
}

static void clearSolution(State& state) {
    state.solution.reset();
    state.step = 0;
    state.cachedStep = -1;
}

// The first node is the source and the last one the sink, like vaja4_cli without arguments
static void setNetwork(State& state, FlowNetwork network, std::string description) {
    state.network = std::move(network);
    state.description = std::move(description);
    state.source = 0;
    state.sink = std::max(state.network.nodeCount() - 1, 0);
    clearSolution(state);

    std::set<std::pair<int, int>> pairs;
    for (const Edge& edge : state.network.edges)
        pairs.insert({edge.from, edge.to});
    state.hasReverse.clear();
    for (const Edge& edge : state.network.edges)
        state.hasReverse.push_back(pairs.contains({edge.to, edge.from}));

    resetLayout(state);
}

static void loadNetwork(State& state) {
    state.error.clear();
    try {
        setNetwork(state, readFlowNetwork(state.path), state.path);
    } catch (const std::exception& error) {
        state.error = error.what();
    }
}

static void generateNetwork(State& state) {
    state.error.clear();
    try {
        std::mt19937_64 rng(state.seed);
        FlowNetwork network = randomNetwork(state.randomNodes, state.randomEdges, state.capacities, rng);
        setNetwork(state, std::move(network), std::format("random network, seed {}", state.seed));
    } catch (const std::exception& error) {
        state.error = error.what();
    }
}

static void saveNetwork(State& state) {
    state.error.clear();
    const std::string path = pickSavePath("graf.txt");
    if (path.empty())
        return;
    try {
        writeFlowNetwork(state.network, path);
        std::snprintf(state.path, sizeof(state.path), "%s", path.c_str());
        state.description = path;
    } catch (const std::exception& error) {
        state.error = error.what();
    }
}

static void solveNetwork(State& state) {
    state.error.clear();
    clearSolution(state);
    const auto search = static_cast<PathSearch>(state.search);
    try {
        state.solution = withNumberType(static_cast<NumberType>(state.capacityType), [&](auto capacityTag) {
            return withNumberType(static_cast<NumberType>(state.flowType), [&](auto flowTag) {
                using C = typename decltype(capacityTag)::type;
                using F = typename decltype(flowTag)::type;
                return solveAs<C, F>(state.network, search, state.epsilon, state.source, state.sink);
            });
        });
        state.solution->capacityType = static_cast<NumberType>(state.capacityType);
        state.solution->flowType = static_cast<NumberType>(state.flowType);
        state.step = state.solution->augmentations;
    } catch (const std::exception& error) {
        state.error = error.what();
    }
}

/**
 * @details Flow over every edge after the first `step` augmenting paths. The last step is the result itself,
 * the others are added up again from the paths (in double, so with float flow they can differ in the last digits).
 */
static const std::vector<double>& shownFlow(State& state) {
    const Solution& solution = *state.solution;
    const int step = state.showSteps ? state.step : solution.augmentations;
    if (step == solution.augmentations)
        return solution.flow;

    if (state.cachedStep != step) {
        state.cachedFlow.assign(solution.flow.size(), 0.0);
        for (int i = 0; i < step; i++)
            for (int e : solution.steps[i].edges)
                state.cachedFlow[e / 2] += e % 2 == 0 ? solution.steps[i].amount : -solution.steps[i].amount;
        state.cachedStep = step;
    }
    return state.cachedFlow;
}

static void drawNetworkControls(State& state) {
    ImGui::SeparatorText("Network file");
    drawPathInput("file", state.path, sizeof(state.path));
    if (ImGui::Button("Load"))
        loadNetwork(state);
    ImGui::SetItemTooltip("First line \"nodes edges\", then one \"u v capacity\" line per edge.\n"
                          "Nodes can be numbers or names.");
    ImGui::SameLine();
    ImGui::BeginDisabled(state.network.nodeCount() == 0);
    if (ImGui::Button("Save as..."))
        saveNetwork(state);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Writes the shown network (e.g. a random one) in the same format");

    ImGui::SeparatorText("Random network");
    ImGui::InputScalar("seed", ImGuiDataType_U64, &state.seed);
    ImGui::InputInt("nodes", &state.randomNodes);
    state.randomNodes = std::clamp(state.randomNodes, 2, maxGeneratedNodes);
    const int maxEdges = state.randomNodes * (state.randomNodes - 1);
    ImGui::InputInt("edges", &state.randomEdges);
    state.randomEdges = std::clamp(state.randomEdges, 0, maxEdges);
    ImGui::SetItemTooltip("Between random pairs of different nodes, at most nodes * (nodes - 1) = %d", maxEdges);

    CapacityDistribution& capacities = state.capacities;
    int kind = static_cast<int>(capacities.kind);
    ImGui::Combo("distribution", &kind, "uniform\0gaussian\0");
    capacities.kind = static_cast<Distribution>(kind);
    ImGui::InputDouble("min", &capacities.min, 0, 0, "%g");
    capacities.min = std::max(capacities.min, 0.0);
    ImGui::InputDouble("max", &capacities.max, 0, 0, "%g");
    capacities.max = std::max(capacities.max, capacities.min);
    if (capacities.kind == Distribution::gaussian) {
        ImGui::InputDouble("standard deviation", &capacities.standardDeviation, 0, 0, "%g");
        capacities.standardDeviation = std::max(capacities.standardDeviation, 1e-9);
        ImGui::SetItemTooltip("The mean is the middle of [min, max], values outside the range are drawn again");
    }
    ImGui::Checkbox("whole numbers", &capacities.wholeNumbers);
    ImGui::SetItemTooltip("Capacities rounded to whole numbers, so every number type gets exactly the same ones");

    if (ImGui::Button("Generate"))
        generateNetwork(state);
    ImGui::SetItemTooltip("The same seed and settings give the same network");
}

// Combo with the node names, true when the choice changed
static bool drawNodeCombo(const char* label, int& node, const FlowNetwork& network) {
    bool changed = false;
    const char* preview = network.nodeCount() > 0 ? network.names[node].c_str() : "";
    if (ImGui::BeginCombo(label, preview)) {
        for (int i = 0; i < network.nodeCount(); i++) {
            ImGui::PushID(i);
            if (ImGui::Selectable(network.names[i].c_str(), i == node)) {
                changed = node != i;
                node = i;
            }
            if (i == node)
                ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    return changed;
}

static void drawSolverControls(State& state) {
    const FlowNetwork& network = state.network;
    ImGui::SeparatorText("Max flow");

    ImGui::BeginDisabled(network.nodeCount() == 0);
    const bool sourceChanged = drawNodeCombo("source", state.source, network);
    const bool sinkChanged = drawNodeCombo("sink", state.sink, network);
    ImGui::EndDisabled();
    if (sourceChanged || sinkChanged) {
        clearSolution(state);
        if (!state.circle)
            resetLayout(state);
    }

    ImGui::RadioButton("BFS (Edmonds-Karp)", &state.search, static_cast<int>(PathSearch::bfs));
    ImGui::SameLine();
    ImGui::RadioButton("DFS", &state.search, static_cast<int>(PathSearch::dfs));

    const int typeCount = static_cast<int>(numberTypeNames.size());
    ImGui::Combo("capacity type", &state.capacityType, numberTypeNames.data(), typeCount);
    ImGui::SetItemTooltip("Type the capacities are stored in, whole number types round them");
    ImGui::Combo("flow type", &state.flowType, numberTypeNames.data(), typeCount);
    ImGui::SetItemTooltip("Type of the flow and of the residual capacity c(u, v) - f(u, v)");

    const auto flowType = static_cast<NumberType>(state.flowType);
    ImGui::BeginDisabled(flowType != NumberType::float32 && flowType != NumberType::float64);
    ImGui::InputDouble("epsilon", &state.epsilon, 0, 0, "%g");
    state.epsilon = std::max(state.epsilon, 0.0);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("With a decimal flow type an edge still has capacity while c(u, v) - f(u, v) > epsilon");

    ImGui::BeginDisabled(network.nodeCount() < 2 || state.source == state.sink);
    if (ImGui::Button("Solve"))
        solveNetwork(state);
    ImGui::EndDisabled();
    if (network.nodeCount() >= 2 && state.source == state.sink)
        ImGui::TextColored(errorColor, "The source and the sink must be different nodes");

    if (!state.solution)
        return;
    const Solution& solution = *state.solution;
    ImGui::SeparatorText("Result");
    ImGui::Text("max flow: %s", solution.maxFlow.c_str());
    ImGui::Text("augmenting paths: %d", solution.augmentations);
    ImGui::Text("time: %.2f us", solution.microseconds);
    ImGui::TextDisabled("%s, capacity %s, flow %s", solution.search == PathSearch::bfs ? "BFS" : "DFS",
                        numberTypeNames[static_cast<int>(solution.capacityType)],
                        numberTypeNames[static_cast<int>(solution.flowType)]);
}

static void drawStepControls(State& state) {
    if (!state.solution)
        return;
    const Solution& solution = *state.solution;

    ImGui::SeparatorText("Partial solutions");
    ImGui::Checkbox("show the augmenting paths one by one", &state.showSteps);
    if (!state.showSteps)
        return;

    const float buttonWidth = ImGui::GetFrameHeight();
    const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::PushItemFlag(ImGuiItemFlags_ButtonRepeat, true);
    if (ImGui::Button("<", {buttonWidth, 0}))
        state.step--;
    ImGui::SameLine(0, spacing);
    if (ImGui::Button(">", {buttonWidth, 0}))
        state.step++;
    ImGui::PopItemFlag();
    ImGui::SameLine(0, spacing);
    ImGui::SetNextItemWidth(ImGui::CalcItemWidth() - 2 * (buttonWidth + spacing));
    ImGui::SliderInt("step", &state.step, 0, solution.augmentations);
    state.step = std::clamp(state.step, 0, solution.augmentations);

    if (state.step == 0) {
        ImGui::TextWrapped("Step 0: no flow yet.");
        return;
    }
    double total = 0;
    for (int i = 0; i < state.step; i++)
        total += solution.steps[i].amount;
    const Step& step = solution.steps[state.step - 1];
    ImGui::TextWrapped("Path %d: %s", state.step, pathText(state.network, step.edges).c_str());
    ImGui::Text("c_f(p) = %s, flow so far = %s", shortNumber(step.amount).c_str(), shortNumber(total).c_str());
}

static void drawLegendItem(ImU32 color, const char* text) {
    ImGui::SameLine();
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(color), "%s", text);
}

static void drawLegend(const State& state) {
    ImGui::TextDisabled("Drag the nodes to move them.");
    drawLegendItem(sourceColor, "source");
    drawLegendItem(sinkColor, "sink");
    if (!state.solution)
        return;
    drawLegendItem(emptyEdgeColor, "no flow");
    drawLegendItem(flowEdgeColor, "flow");
    drawLegendItem(fullEdgeColor, "full");
    if (state.showSteps && state.step > 0) {
        drawLegendItem(forwardPathColor, "path");
        drawLegendItem(backwardPathColor, "path, flow sent back");
    }
}

struct Label {
    ImVec2 centre;
    std::string text;
};

/**
 * @details The network drawn on a canvas filling the rest of the window: the input network before solving,
 * the flow after it (or after the chosen step), "flow/capacity" on every edge.
 */
static void drawGraph(State& state) {
    const FlowNetwork& network = state.network;
    const int nodeCount = network.nodeCount();

    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 available = ImGui::GetContentRegionAvail();
    const ImVec2 size{std::max(available.x, 200.0f), std::max(available.y, 200.0f)};
    ImGui::InvisibleButton("canvas", size);

    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(origin, origin + size, backgroundColor);
    draw->PushClipRect(origin, origin + size, true);

    // Node centres are in [0, 1] x [0, 1], the margin leaves room for the circles on the border
    const ImVec2 margin{60, 40};
    const ImVec2 area{std::max(size.x - 2 * margin.x, 1.0f), std::max(size.y - 2 * margin.y, 1.0f)};
    const auto toScreen = [&](ImVec2 position) { return origin + margin + position * area; };

    std::vector<float> radius(nodeCount);
    for (int i = 0; i < nodeCount; i++)
        radius[i] = std::max(minNodeRadius, ImGui::CalcTextSize(network.names[i].c_str()).x * 0.5f + 8);

    const ImVec2 mouse = ImGui::GetMousePos();
    if (ImGui::IsItemActivated()) {
        for (int i = nodeCount - 1; i >= 0; i--) {
            const ImVec2 distance = mouse - toScreen(state.positions[i]);
            if (distance.x * distance.x + distance.y * distance.y <= radius[i] * radius[i]) {
                state.dragged = i;
                break;
            }
        }
    }
    if (!ImGui::IsItemActive()) {
        state.dragged = -1;
    } else if (state.dragged >= 0) {
        const ImVec2 position = (mouse - origin - margin) / area;
        state.positions[state.dragged] = {std::clamp(position.x, 0.0f, 1.0f), std::clamp(position.y, 0.0f, 1.0f)};
    }

    const Solution* solution = state.solution ? &*state.solution : nullptr;
    const std::vector<double>* flow = solution ? &shownFlow(state) : nullptr;
    const double full = solution ? std::max(solution->epsilon, 1e-9) : 0;

    // Edges on the shown augmenting path: 1 used forwards, -1 used backwards (flow sent back)
    std::vector<int> onPath(network.edges.size(), 0);
    if (solution && state.showSteps && state.step > 0)
        for (int e : solution->steps[state.step - 1].edges)
            onPath[e / 2] = e % 2 == 0 ? 1 : -1;

    const auto capacityOf = [&](size_t i) { return solution ? solution->capacity[i] : network.edges[i].capacity; };
    const auto isShown = [&](size_t i) {
        const Edge& edge = network.edges[i];
        return edge.from != edge.to && (!state.hideZeroEdges || capacityOf(i) > 0 || onPath[i] != 0);
    };

    size_t shownEdges = 0;
    for (size_t i = 0; i < network.edges.size(); i++)
        shownEdges += isShown(i);
    const bool labels = state.showLabels && shownEdges <= static_cast<size_t>(maxLabeledEdges);

    std::vector<Label> edgeLabels;
    for (size_t i = 0; i < network.edges.size(); i++) {
        if (!isShown(i))
            continue;
        const Edge& edge = network.edges[i];
        ImVec2 p = toScreen(state.positions[edge.from]);
        ImVec2 q = toScreen(state.positions[edge.to]);
        const ImVec2 difference = q - p;
        const float length = std::sqrt(difference.x * difference.x + difference.y * difference.y);
        if (length < 1)
            continue;
        const ImVec2 direction = difference / length;
        const ImVec2 normal{-direction.y, direction.x}; // to the right of the edge on the screen
        if (state.hasReverse[i]) {
            p += normal * 6;
            q += normal * 6;
        }
        const ImVec2 start = p + direction * radius[edge.from];
        const ImVec2 end = q - direction * radius[edge.to];

        const double capacity = capacityOf(i);
        ImU32 color = edgeColor;
        float thickness = 1.5f;
        if (onPath[i] != 0) {
            color = onPath[i] > 0 ? forwardPathColor : backwardPathColor;
            thickness = 4.0f;
        } else if (flow) {
            const double value = (*flow)[i];
            if (value <= 1e-12) {
                color = emptyEdgeColor;
            } else {
                color = capacity - value <= full ? fullEdgeColor : flowEdgeColor;
                thickness = 1.5f + 2.5f * static_cast<float>(std::clamp(value / capacity, 0.0, 1.0));
            }
        }

        const float arrow = 9.0f + thickness;
        draw->AddLine(start, end - direction * arrow * 0.8f, color, thickness);
        draw->AddTriangleFilled(end, end - direction * arrow + normal * arrow * 0.45f,
                                end - direction * arrow - normal * arrow * 0.45f, color);

        if (labels) {
            std::string text = flow ? shortNumber((*flow)[i]) + "/" + shortNumber(capacity) : shortNumber(capacity);
            const float offset = state.hasReverse[i] ? ImGui::GetTextLineHeight() * 0.5f + 3 : 0;
            edgeLabels.push_back({(start + end) * 0.5f + normal * offset, std::move(text)});
        }
    }

    for (const Label& label : edgeLabels) {
        const ImVec2 textSize = ImGui::CalcTextSize(label.text.c_str());
        const ImVec2 corner = label.centre - textSize * 0.5f;
        draw->AddRectFilled(corner - ImVec2(2, 1), corner + textSize + ImVec2(2, 1), labelBackgroundColor, 3);
        draw->AddText(corner, textColor, label.text.c_str());
    }

    for (int i = 0; i < nodeCount; i++) {
        const ImVec2 centre = toScreen(state.positions[i]);
        const ImU32 fill = i == state.source ? sourceColor : i == state.sink ? sinkColor : nodeColor;
        draw->AddCircleFilled(centre, radius[i], fill);
        draw->AddCircle(centre, radius[i], textColor, 0, i == state.dragged ? 2.5f : 1.5f);
        const char* name = network.names[i].c_str();
        draw->AddText(centre - ImGui::CalcTextSize(name) * 0.5f, textColor, name);
    }

    draw->PopClipRect();
    if (state.dragged >= 0)
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
}

static void drawGraphTab(State& state) {
    const FlowNetwork& network = state.network;
    if (network.nodeCount() == 0) {
        ImGui::TextDisabled("Load or generate a network.");
        return;
    }

    ImGui::Text("%s: %d nodes, %zu edges", state.description.c_str(), network.nodeCount(), network.edges.size());
    if (ImGui::Checkbox("circle layout", &state.circle))
        resetLayout(state);
    ImGui::SameLine();
    if (ImGui::Button("Reset layout"))
        resetLayout(state);
    ImGui::SameLine();
    ImGui::Checkbox("edge labels", &state.showLabels);
    ImGui::SetItemTooltip("Hidden anyway with more than %d edges", maxLabeledEdges);
    ImGui::SameLine();
    ImGui::Checkbox("hide edges with capacity 0", &state.hideZeroEdges);
    drawLegend(state);
    drawGraph(state);
}

static void drawOutputTab(State& state) {
    if (!state.solution) {
        ImGui::TextDisabled("Press Solve.");
        return;
    }
    Solution& solution = *state.solution;

    ImGui::SeparatorText("Flow over every edge (as vaja4_cli prints it)");
    ImGui::InputTextMultiline("##output", solution.output.data(), solution.output.size() + 1,
                              {-1, ImGui::GetContentRegionAvail().y * 0.5f}, ImGuiInputTextFlags_ReadOnly);

    ImGui::SeparatorText("Augmenting paths");
    const ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY;
    if (ImGui::BeginTable("paths", 3, flags)) {
        ImGui::TableSetupColumn("step", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("c_f(p)", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("path", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();

        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(solution.steps.size()));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; i++) {
                const Step& step = solution.steps[i];
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Text("%d", i + 1);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(shortNumber(step.amount).c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(pathText(state.network, step.edges).c_str());
            }
        }
        ImGui::EndTable();
    }
}

int main() {
    glfwSetErrorCallback([](int error, const char* description) {
        std::fprintf(stderr, "GLFW error %d: %s\n", error, description);
    });
    if (!glfwInit())
        return 1;
    if (NFD_Init() != NFD_OKAY)
        std::fprintf(stderr, "File dialogs unavailable: %s\n", NFD_GetError());

#if defined(__APPLE__)
    // macOS only offers GL 3.2+ as a forward-compatible core profile
    const char* glslVersion = "#version 150";
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
#else
    const char* glslVersion = "#version 130";
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
#endif

    GLFWwindow* window = glfwCreateWindow(1280, 800, "vaja4 - Max flow", nullptr, nullptr);
    if (!window) {
        glfwTerminate();
        return 1;
    }
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::StyleColorsDark();
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init(glslVersion);

    // graf.txt is the default network, drawn right away
    State state;
    loadNetwork(state);

    while (!glfwWindowShouldClose(window)) {
        glfwPollEvents();
        if (glfwGetWindowAttrib(window, GLFW_ICONIFIED)) {
            glfwWaitEvents();
            continue;
        }

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        // Single window filling the whole viewport
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(viewport->WorkPos);
        ImGui::SetNextWindowSize(viewport->WorkSize);
        ImGui::Begin("Max flow", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus);

        if (ImGui::BeginTable("layout", 2, ImGuiTableFlags_Resizable)) {
            ImGui::TableSetupColumn("controls", ImGuiTableColumnFlags_WidthFixed, 400);
            ImGui::TableSetupColumn("results", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableNextColumn();
            if (ImGui::BeginChild("controls")) {
                drawNetworkControls(state);
                drawSolverControls(state);
                drawStepControls(state);
                if (!state.error.empty()) {
                    ImGui::Separator();
                    ImGui::PushTextWrapPos();
                    ImGui::TextColored(errorColor, "%s", state.error.c_str());
                    ImGui::PopTextWrapPos();
                }
            }
            ImGui::EndChild();

            ImGui::TableNextColumn();
            if (ImGui::BeginTabBar("tabs")) {
                if (ImGui::BeginTabItem("Graph")) {
                    drawGraphTab(state);
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("Output")) {
                    drawOutputTab(state);
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }
            ImGui::EndTable();
        }

        ImGui::End();

        ImGui::Render();
        int width, height;
        glfwGetFramebufferSize(window, &width, &height);
        glViewport(0, 0, width, height);
        glClearColor(0.1f, 0.1f, 0.1f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(window);
    }

    NFD_Quit();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
