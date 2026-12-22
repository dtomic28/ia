#include <format>
#include <iostream>
#include <random>
#include <string>
#include <vector>

#include "lp_generators.h"
#include "simplex.h"
#if __has_include("simplex_llm.h")
#include "simplex_llm.h"
#define HAS_SIMPLEX_LLM
#endif

/**
 * @details Solves one program with 32-bit or 64-bit numbers and prints two lines:
 *   status pivots z
 *   x1 x2 ... x(n+m)
 * With a shuffle seed other than 0 the constraints and variables are shuffled first,
 * x is mapped back to the original order, so runs with different seeds can be compared directly.
 * Numbers are printed with all their digits ({} prints the shortest form that reads back exactly).
 * Solver is Simplex<T> (simplex.h) or llm::Simplex<T> (simplex_llm.h).
 */
template<typename T, typename Solver>
int solveAndPrint(const std::string& path, uint64_t shuffleSeed) {
    const LinearProgram<T> original = readLinearProgram<T>(path);

    LinearProgram<T> lp = original;
    std::vector<int> variableOrder(original.size());
    for (int i = 0; i < original.size(); i++)
        variableOrder[i] = i;

    if (shuffleSeed != 0) {
        std::mt19937_64 rng(shuffleSeed);
        ShuffledProgram<T> shuffledProgram = shuffled(original, rng);
        lp = std::move(shuffledProgram.lp);
        variableOrder = std::move(shuffledProgram.variableOrder);
    }

    Solver solver(lp);
    const SimplexResult<T> result = solver.solve();

    const char* status = "optimal";
    switch (result.status) {
        case SimplexStatus::infeasible:
            status = "infeasible";
            break;
        case SimplexStatus::unbounded:
            status = "unbounded";
            break;
        case SimplexStatus::optimal:
            break;
    }
    std::cout << std::format("{} {} {}\n", status, solver.pivotCount(), result.z);

    std::vector<T> x(original.size(), T{});
    for (size_t k = 0; k < result.x.size(); k++)
        x[variableOrder[k]] = result.x[k];
    for (size_t i = 0; i < x.size(); i++)
        std::cout << std::format("{}{}", i == 0 ? "" : " ", x[i]);
    std::cout << '\n';
    return 0;
}

// Usage: vaja3_stability <float|double> <file> [shuffleSeed] [base|llm] [epsilon]
// epsilon replaces the default one in simplex.h, simplex_llm.h has its own
int main(int argc, char* argv[]) {
    if (argc < 3 || argc > 6) {
        std::cerr << "Usage: vaja3_stability <float|double> <file> [shuffleSeed] [base|llm] [epsilon]\n";
        return 1;
    }

    const std::string type = argv[1];
    const std::string path = argv[2];
    const std::string implementation = argc >= 5 ? argv[4] : "base";
    try {
        const uint64_t shuffleSeed = argc >= 4 ? std::stoull(argv[3]) : 0;
        if (argc == 6) {
            defaultEpsilon<float> = std::stof(argv[5]);
            defaultEpsilon<double> = std::stod(argv[5]);
        }
        if (implementation == "base" && type == "float")
            return solveAndPrint<float, Simplex<float>>(path, shuffleSeed);
        if (implementation == "base" && type == "double")
            return solveAndPrint<double, Simplex<double>>(path, shuffleSeed);
#ifdef HAS_SIMPLEX_LLM
        if (implementation == "llm" && type == "float")
            return solveAndPrint<float, llm::Simplex<float>>(path, shuffleSeed);
        if (implementation == "llm" && type == "double")
            return solveAndPrint<double, llm::Simplex<double>>(path, shuffleSeed);
#endif
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }

    std::cerr << "Unknown type or implementation: " << type << ", " << implementation
              << ", use float or double and base or llm\n";
    return 1;
}
