#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <future>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <nfd.h>

#include "shamir.h"
#include "file_joiner.h"
#include "file_splitter.h"

inline constexpr size_t pathSize = 1024;
inline constexpr int maxShares = 1000;
inline constexpr ImVec4 errorColor{1.0f, 0.4f, 0.4f, 1.0f};
inline constexpr ImVec4 okColor{0.4f, 1.0f, 0.4f, 1.0f};

template <typename Function>
static double measureMicroseconds(Function&& function) {
    const auto start = std::chrono::steady_clock::now();
    function();
    const auto end = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::micro>(end - start).count();
}

// Parses a non-negative decimal number of any size
static std::optional<cpp_int> parseDecimal(const char* text) {
    if (*text == '\0' || std::strspn(text, "0123456789") != std::strlen(text))
        return std::nullopt;
    return cpp_int(text);
}

static std::string absolutePath(const std::string& path) {
    std::error_code error;
    const std::filesystem::path absolute = std::filesystem::absolute(path, error);
    return error ? path : absolute.string();
}

static std::string formatBytes(uint64_t bytes) {
    char text[64];
    if (bytes < 1024)
        std::snprintf(text, sizeof(text), "%llu B", static_cast<unsigned long long>(bytes));
    else if (bytes < 1024 * 1024)
        std::snprintf(text, sizeof(text), "%.1f KiB", static_cast<double>(bytes) / 1024.0);
    else
        std::snprintf(text, sizeof(text), "%.2f MiB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    return text;
}

static void drawGeneratorControls(uint64_t& seed) {
    ImGui::SeparatorText("Super-Duper generator");
    ImGui::InputScalar("seed", ImGuiDataType_U64, &seed);
    if (ImGui::Button("Reset generator"))
        resetSuperDuper(seed);
    ImGui::SetItemTooltip("Restarts Super-Duper LCG(2^32, 69069, 1, seed).\n"
                          "The same seed gives the same coefficients.");
}

// n and k inputs, keeps 1 <= k <= n
static void drawNK(int& n, int& k) {
    ImGui::InputInt("n (shares)", &n);
    n = std::clamp(n, 1, maxShares);
    ImGui::InputInt("k (needed)", &k);
    k = std::clamp(k, 1, n);
}

enum class PathKind { open, save, folder };

// Text field for a path with a "..." button that opens the native file dialog
static void drawPathInput(const char* label, char* path, size_t size, PathKind kind) {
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
        const std::string fileName = std::filesystem::path(path).filename().string();
        nfdu8char_t* chosen = nullptr;
        nfdresult_t result = NFD_CANCEL;
        switch (kind) {
            case PathKind::open: result = NFD_OpenDialogU8(&chosen, nullptr, 0, startFolder.c_str()); break;
            case PathKind::save:
                result = NFD_SaveDialogU8(&chosen, nullptr, 0, startFolder.c_str(), fileName.c_str());
                break;
            case PathKind::folder: result = NFD_PickFolderU8(&chosen, startFolder.c_str()); break;
        }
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

// Opens a dialog where several files can be picked at once
static std::vector<std::string> pickFiles() {
    std::vector<std::string> paths;
    const std::string startFolder = std::filesystem::current_path().string();
    const nfdu8filteritem_t filter{"Shares", "shr"};
    const nfdpathset_t* set = nullptr;
    const nfdresult_t result = NFD_OpenDialogMultipleU8(&set, &filter, 1, startFolder.c_str());
    if (result == NFD_ERROR)
        std::fprintf(stderr, "File dialog error: %s\n", NFD_GetError());
    if (result != NFD_OKAY)
        return paths;

    nfdpathsetsize_t count = 0;
    NFD_PathSet_GetCount(set, &count);
    for (nfdpathsetsize_t i = 0; i < count; i++) {
        nfdu8char_t* path = nullptr;
        if (NFD_PathSet_GetPathU8(set, i, &path) == NFD_OKAY) {
            paths.emplace_back(path);
            NFD_PathSet_FreePathU8(path);
        }
    }
    NFD_PathSet_Free(set);
    return paths;
}

// ---------------------------------------------------------------- Number tab

struct NumberShare {
    Share share;
    std::string y;    // converting big numbers every frame is slow, so the text is made once
    bool selected;
};

struct NumberReconstruction {
    std::string usedX;
    std::string robust;
    std::string robustError;
    double robustMicroseconds{0};
    bool robustCorrect{false};

    // Listing 2 with float (as in the assignment), double and two Boost types with more digits
    struct Naive {
        const char* name;
        std::string value;
        bool correct;
        double microseconds;
    };
    std::vector<Naive> naive;
};

// Listing 2 with Real numbers, the value is shown with 3 decimals so the rounding errors are visible
template <typename Real>
static NumberReconstruction::Naive reconstructNaiveAs(const char* name, const std::vector<Share>& shares,
                                                      const cpp_int& secret) {
    Real value = 0;
    const double time = measureMicroseconds([&] { value = reconstructNaive<Real>(shares); });
    std::ostringstream text;
    text.setf(std::ios::fixed);
    text.precision(3);
    text << value;
    return {name, text.str(), roundsTo(value, secret), time};
}

struct NumberState {
    uint64_t seed{0};
    char secret[4096]{"1234"};
    int n{6};
    int k{3};
    uint64_t maxA{maxCoefficient};

    std::string error;
    cpp_int splitSecret;
    std::vector<std::string> coefficients;
    std::vector<NumberShare> shares;
    double splitMicroseconds{0};
    std::optional<NumberReconstruction> reconstruction;
};

static void splitNumber(NumberState& state) {
    state.error.clear();
    state.reconstruction.reset();
    const std::optional<cpp_int> secret = parseDecimal(state.secret);
    if (!secret) {
        state.error = "S must be a non-negative decimal number";
        return;
    }

    const auto k = static_cast<uint32_t>(state.k);
    const auto n = static_cast<uint32_t>(state.n);
    std::vector<cpp_int> a;
    std::vector<Share> shares;
    state.splitMicroseconds = measureMicroseconds([&] {
        a = randomPolynomial(*secret, k, SuperDuper, state.maxA);
        shares.resize(n);
        for (uint32_t x = 1; x <= n; x++) {
            shares[x - 1].x = x;
            evaluate(a, x, shares[x - 1].y);
        }
    });

    state.splitSecret = *secret;
    state.coefficients.clear();
    for (const cpp_int& coefficient : a)
        state.coefficients.push_back(coefficient.str());
    state.shares.clear();
    for (uint32_t i = 0; i < n; i++)
        state.shares.push_back({shares[i], shares[i].y.str(), i < k});
}

static void reconstructNumber(NumberState& state) {
    std::vector<Share> picked;
    NumberReconstruction result;
    for (const NumberShare& share : state.shares) {
        if (!share.selected)
            continue;
        picked.push_back(share.share);
        result.usedX += (result.usedX.empty() ? "" : ", ") + std::to_string(share.share.x);
    }

    cpp_int robust;
    try {
        result.robustMicroseconds = measureMicroseconds([&] { robust = reconstructRobust(picked); });
        result.robust = robust.str();
        result.robustCorrect = robust == state.splitSecret;
    } catch (const std::exception& error) {
        result.robustError = error.what();
    }

    const cpp_int& secret = state.splitSecret;
    result.naive = {
        reconstructNaiveAs<float>("listing 2 (float)", picked, secret),
        reconstructNaiveAs<double>("listing 2 (double)", picked, secret),
        reconstructNaiveAs<cpp_bin_float_50>("listing 2 (bin_float_50)", picked, secret),
        reconstructNaiveAs<cpp_bin_float_100>("listing 2 (bin_float_100)", picked, secret),
    };
    state.reconstruction = result;
}

static void drawNumberControls(NumberState& state) {
    const ImU64 one = 1;
    drawGeneratorControls(state.seed);

    ImGui::SeparatorText("Secret");
    ImGui::InputTextMultiline("S", state.secret, sizeof(state.secret), {0, 60}, ImGuiInputTextFlags_CharsDecimal);
    drawNK(state.n, state.k);
    ImGui::InputScalar("max a", ImGuiDataType_U64, &state.maxA, &one);
    state.maxA = std::clamp<uint64_t>(state.maxA, 1, maxCoefficient);
    ImGui::SetItemTooltip("a1 ... a(k-1) are drawn from [1, max a].\n"
                          "Listing 1 uses 2^32 - 1, lower it to see when listing 2 starts working.");

    if (ImGui::Button("Split"))
        splitNumber(state);
    ImGui::SetItemTooltip("a0 = S, random a1 ... a(k-1), share x is <x, f(x)>");

    if (!state.error.empty())
        ImGui::TextColored(errorColor, "%s", state.error.c_str());

    if (state.shares.empty())
        return;

    ImGui::SeparatorText("Reconstruct");
    int selected = 0;
    for (const NumberShare& share : state.shares)
        selected += share.selected;
    ImGui::Text("%d shares selected, k = %d", selected, state.k);
    if (selected < state.k)
        ImGui::TextColored(errorColor, "With fewer than k shares the result is wrong");

    ImGui::BeginDisabled(selected == 0);
    if (ImGui::Button("Reconstruct from selected"))
        reconstructNumber(state);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Listing 3 with integers, listing 2 with float, double and Boost cpp_bin_float");
}

static void drawNumberResults(NumberState& state) {
    const ImGuiTableFlags tableFlags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg;

    ImGui::SeparatorText("Polynomial");
    if (state.shares.empty()) {
        ImGui::TextDisabled("Press Split.");
        return;
    }
    ImGui::Text("split in %.2f us", state.splitMicroseconds);
    std::string polynomial = "f(x) = " + state.coefficients[0];
    for (size_t i = 1; i < state.coefficients.size(); i++)
        polynomial += " + " + state.coefficients[i] + (i == 1 ? " x" : " x^" + std::to_string(i));
    ImGui::TextWrapped("%s", polynomial.c_str());

    ImGui::SeparatorText("Shares");
    if (ImGui::BeginTable("shares", 3, tableFlags | ImGuiTableFlags_ScrollY, {0, 300})) {
        ImGui::TableSetupColumn("use", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("x", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("y = f(x)", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        for (NumberShare& share : state.shares) {
            ImGui::PushID(static_cast<int>(share.share.x));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Checkbox("##use", &share.selected);
            ImGui::TableNextColumn();
            ImGui::Text("%u", share.share.x);
            ImGui::TableNextColumn();
            ImGui::TextWrapped("%s", share.y.c_str());
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    ImGui::SeparatorText("Reconstruction");
    const auto& result = state.reconstruction;
    if (!result) {
        ImGui::TextDisabled("Select shares and press Reconstruct from selected.");
        return;
    }
    ImGui::Text("from shares x = %s", result->usedX.c_str());
    if (ImGui::BeginTable("reconstruction", 4, tableFlags)) {
        ImGui::TableSetupColumn("method", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("S", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("correct", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("time [us]", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();

        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted("listing 3 (integers)");
        ImGui::TableNextColumn();
        if (result->robustError.empty())
            ImGui::TextWrapped("%s", result->robust.c_str());
        else
            ImGui::TextColored(errorColor, "%s", result->robustError.c_str());
        ImGui::TableNextColumn();
        ImGui::TextColored(result->robustCorrect ? okColor : errorColor, "%s", result->robustCorrect ? "yes" : "no");
        ImGui::TableNextColumn();
        ImGui::Text("%.2f", result->robustMicroseconds);

        for (const auto& naive : result->naive) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(naive.name);
            ImGui::TableNextColumn();
            ImGui::TextWrapped("%s", naive.value.c_str());
            ImGui::TableNextColumn();
            ImGui::TextColored(naive.correct ? okColor : errorColor, "%s", naive.correct ? "yes" : "no");
            ImGui::TableNextColumn();
            ImGui::Text("%.2f", naive.microseconds);
        }
        ImGui::EndTable();
    }
}

// ---------------------------------------------------------------- Files tab

struct SplitResult {
    std::string error;
    std::string inputPath;
    SplitMode mode{SplitMode::wholeFile};
    int n{0};
    int k{0};
    uint64_t inputBytes{0};
    std::vector<std::string> sharePaths;
    std::vector<uint64_t> shareBytes;
    double milliseconds{0};
};

struct ReconstructResult {
    std::string error;
    std::vector<std::string> sharePaths;
    std::string outputPath;
    uint64_t outputBytes{0};
    double milliseconds{0};
};

struct FileState {
    uint64_t seed{0};
    SplitMode mode{SplitMode::bytes};
    int n{5};
    int k{3};
    char inputPath[pathSize]{""};
    char outputFolder[pathSize]{"shares"};
    char prefix[256]{"share"};

    std::vector<std::string> shares;
    char reconstructedPath[pathSize]{"reconstructed.bin"};

    // Long operations run on a background thread so the window keeps drawing.
    // The results below are only written by that thread and only read once it has finished.
    std::future<void> job;
    const char* jobName{""};
    std::atomic<double> progress{0.0};

    std::optional<SplitResult> split;
    std::optional<ReconstructResult> reconstruction;
};

static bool isRunning(const FileState& state) {
    return state.job.valid() && state.job.wait_for(std::chrono::seconds(0)) != std::future_status::ready;
}

static void startJob(FileState& state, const char* name, std::function<void()> function) {
    state.jobName = name;
    state.progress = 0.0;
    state.job = std::async(std::launch::async, std::move(function));
}

static void startSplit(FileState& state) {
    SplitResult settings;
    settings.inputPath = absolutePath(state.inputPath);
    settings.mode = state.mode;
    settings.n = state.n;
    settings.k = state.k;
    const std::string outputFolder = state.outputFolder;
    const std::string prefix = state.prefix;

    startJob(state, "Splitting file", [&state, settings, outputFolder, prefix] {
        SplitResult result = settings;
        const auto onProgress = [&state](double fraction) { state.progress = fraction; };
        try {
            std::error_code error;
            if (!std::filesystem::is_regular_file(result.inputPath, error))
                throw std::runtime_error("Input file " + result.inputPath + " does not exist");
            if (prefix.empty() || prefix.find_first_of("/\\") != std::string::npos)
                throw std::runtime_error("The prefix must be a non-empty file name");

            std::vector<std::filesystem::path> paths;
            result.milliseconds = measureMicroseconds([&] {
                FileSplitter splitter(static_cast<uint32_t>(result.k), static_cast<uint32_t>(result.n), result.mode,
                                      SuperDuper);
                paths = splitter.split(result.inputPath, outputFolder, prefix, onProgress);
            }) / 1000.0;

            result.inputBytes = std::filesystem::file_size(result.inputPath, error);
            for (const auto& path : paths) {
                result.sharePaths.push_back(absolutePath(path.string()));
                result.shareBytes.push_back(std::filesystem::file_size(path, error));
            }
        } catch (const std::exception& error) {
            result.error = error.what();
        }
        state.split = result;
    });
}

static void startReconstruction(FileState& state) {
    const std::vector<std::string> shares = state.shares;
    const std::string outputPath = state.reconstructedPath;

    startJob(state, "Reconstructing file", [&state, shares, outputPath] {
        ReconstructResult result;
        result.sharePaths = shares;
        result.outputPath = absolutePath(outputPath);
        const auto onProgress = [&state](double fraction) { state.progress = fraction; };
        try {
            result.milliseconds =
                measureMicroseconds([&] { FileJoiner().join(shares, outputPath, onProgress); }) / 1000.0;
            std::error_code error;
            result.outputBytes = std::filesystem::file_size(outputPath, error);
        } catch (const std::exception& error) {
            result.error = error.what();
        }
        state.reconstruction = result;
    });
}

static void drawShareList(FileState& state) {
    const float listHeight = ImGui::GetTextLineHeightWithSpacing() * 7;
    if (ImGui::BeginTable("shareList", 2, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY,
                          {0, listHeight})) {
        ImGui::TableSetupColumn("share file", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();

        std::optional<size_t> removed;
        for (size_t i = 0; i < state.shares.size(); i++) {
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(std::filesystem::path(state.shares[i]).filename().string().c_str());
            ImGui::SetItemTooltip("%s", state.shares[i].c_str());
            ImGui::TableNextColumn();
            if (ImGui::SmallButton("x"))
                removed = i;
            ImGui::PopID();
        }
        if (removed)
            state.shares.erase(state.shares.begin() + static_cast<std::ptrdiff_t>(*removed));
        ImGui::EndTable();
    }

    if (ImGui::Button("Add shares...")) {
        for (std::string& path : pickFiles())
            if (std::find(state.shares.begin(), state.shares.end(), path) == state.shares.end())
                state.shares.push_back(std::move(path));
    }
    ImGui::SetItemTooltip("Pick k share files, several at once with Cmd/Ctrl or Shift");
    ImGui::SameLine();
    if (ImGui::Button("Clear"))
        state.shares.clear();
}

static void drawFileControls(FileState& state) {
    const bool running = isRunning(state);
    if (running) {
        ImGui::SeparatorText(state.jobName);
        ImGui::ProgressBar(static_cast<float>(state.progress), {-FLT_MIN, 0});
    }

    ImGui::BeginDisabled(running);
    drawGeneratorControls(state.seed);

    ImGui::SeparatorText("Split");
    if (ImGui::RadioButton("whole file", state.mode == SplitMode::wholeFile))
        state.mode = SplitMode::wholeFile;
    ImGui::SetItemTooltip("The whole file is one BigInt secret, a share is x and one big y");
    ImGui::SameLine();
    if (ImGui::RadioButton("by bytes", state.mode == SplitMode::bytes))
        state.mode = SplitMode::bytes;
    ImGui::SetItemTooltip("Every byte is its own secret, a share is x y(1) y(2) ...");

    drawNK(state.n, state.k);
    drawPathInput("input file", state.inputPath, pathSize, PathKind::open);
    drawPathInput("output folder", state.outputFolder, pathSize, PathKind::folder);
    ImGui::InputText("prefix", state.prefix, sizeof(state.prefix));
    ImGui::TextDisabled("writes %s_1%s ... %s_%d%s", state.prefix, shareExtension, state.prefix, state.n,
                        shareExtension);

    if (ImGui::Button("Split file"))
        startSplit(state);

    ImGui::SeparatorText("Reconstruct");
    drawShareList(state);
    drawPathInput("output file", state.reconstructedPath, pathSize, PathKind::save);
    ImGui::BeginDisabled(state.shares.empty());
    if (ImGui::Button("Reconstruct file"))
        startReconstruction(state);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Listing 3, only the first k shares are used");

    ImGui::EndDisabled();
}

static void drawFileResults(FileState& state) {
    if (isRunning(state)) {
        ImGui::TextDisabled("Working...");
        return;
    }

    const ImGuiTableFlags tableFlags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg;

    ImGui::SeparatorText("Split");
    if (const auto& split = state.split) {
        if (!split->error.empty()) {
            ImGui::TextColored(errorColor, "%s", split->error.c_str());
        } else {
            ImGui::Text("Split %s (%s) into %d shares, k = %d, in %.2f ms", toString(split->mode),
                        formatBytes(split->inputBytes).c_str(), split->n, split->k, split->milliseconds);
            ImGui::TextWrapped("from: %s", split->inputPath.c_str());
            if (ImGui::BeginTable("splitShares", 2, tableFlags)) {
                ImGui::TableSetupColumn("share", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("size", ImGuiTableColumnFlags_WidthFixed);
                ImGui::TableHeadersRow();
                for (size_t i = 0; i < split->sharePaths.size(); i++) {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextWrapped("%s", split->sharePaths[i].c_str());
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(formatBytes(split->shareBytes[i]).c_str());
                }
                ImGui::EndTable();
            }
            if (ImGui::Button("Use the first k shares for reconstruction"))
                state.shares.assign(split->sharePaths.begin(), split->sharePaths.begin() + split->k);
        }
    } else {
        ImGui::TextDisabled("Pick a file and press Split file.");
    }

    ImGui::SeparatorText("Reconstruction");
    if (const auto& reconstruction = state.reconstruction) {
        if (!reconstruction->error.empty()) {
            ImGui::TextColored(errorColor, "%s", reconstruction->error.c_str());
        } else {
            ImGui::Text("Reconstructed %s in %.2f ms", formatBytes(reconstruction->outputBytes).c_str(),
                        reconstruction->milliseconds);
            ImGui::TextWrapped("to: %s", reconstruction->outputPath.c_str());
            ImGui::TextUnformatted("from:");
            for (const std::string& path : reconstruction->sharePaths)
                ImGui::BulletText("%s", path.c_str());
        }
    } else {
        ImGui::TextDisabled("Add share files and press Reconstruct file.");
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

    GLFWwindow* window = glfwCreateWindow(1280, 800, "vaja2 - Shamir secret sharing", nullptr, nullptr);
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

    NumberState numberState;
    FileState fileState;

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
        ImGui::Begin("Shamir", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus);

        if (ImGui::BeginTabBar("tabs")) {
            if (ImGui::BeginTabItem("Files")) {
                if (ImGui::BeginTable("fileLayout", 2, ImGuiTableFlags_Resizable)) {
                    ImGui::TableSetupColumn("controls", ImGuiTableColumnFlags_WidthFixed, 440);
                    ImGui::TableSetupColumn("results", ImGuiTableColumnFlags_WidthStretch);
                    ImGui::TableNextColumn();
                    drawFileControls(fileState);
                    ImGui::TableNextColumn();
                    if (ImGui::BeginChild("fileResults"))
                        drawFileResults(fileState);
                    ImGui::EndChild();
                    ImGui::EndTable();
                }
                ImGui::EndTabItem();
            }

            if (ImGui::BeginTabItem("Number")) {
                if (ImGui::BeginTable("numberLayout", 2, ImGuiTableFlags_Resizable)) {
                    ImGui::TableSetupColumn("controls", ImGuiTableColumnFlags_WidthFixed, 380);
                    ImGui::TableSetupColumn("results", ImGuiTableColumnFlags_WidthStretch);
                    ImGui::TableNextColumn();
                    // Both tabs draw from SuperDuper, so the number tab waits while a file job uses it
                    ImGui::BeginDisabled(isRunning(fileState));
                    drawNumberControls(numberState);
                    ImGui::EndDisabled();
                    ImGui::TableNextColumn();
                    if (ImGui::BeginChild("numberResults"))
                        drawNumberResults(numberState);
                    ImGui::EndChild();
                    ImGui::EndTable();
                }
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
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

    // The job writes into fileState, so it has to finish before fileState goes away
    if (fileState.job.valid())
        fileState.job.wait();

    NFD_Quit();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
