#pragma once

#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>
#include <numeric>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "simplex.h"

/**
 * @details Random linear program in slack form with only positive values (listing 5).
 * Coefficients of A and c are whole numbers from [1, maxValue], b from [1, maxValue * n],
 * so every constraint allows some of each variable and the program is always bounded.
 */
template<typename T>
LinearProgram<T> randomLinearProgram(int n, int m, std::mt19937_64& rng, int maxValue = 100) {
    std::uniform_int_distribution<int> coefficient(1, maxValue);
    std::uniform_int_distribution<int> limit(1, maxValue * n);

    LinearProgram<T> lp;
    lp.n = n;
    lp.m = m;
    lp.A = Matrix<T>(lp.size(), lp.size());
    lp.b.assign(lp.size(), T{});
    lp.c.assign(lp.size(), T{});

    for (int i = n; i < lp.size(); i++) {
        for (int j = 0; j < n; j++)
            lp.A(i, j) = static_cast<T>(coefficient(rng));
        lp.b[i] = static_cast<T>(limit(rng));
    }
    for (int j = 0; j < n; j++)
        lp.c[j] = static_cast<T>(coefficient(rng));
    return lp;
}

/**
 * @details Klee-Minty cube, the same family as simplexTezko.txt:
 *   max  sum 2^(n-j) x_j
 *   row i: sum over j < i of 2^(i-j+1) x_j + x_i <= 5^i
 * With "first c[e] > 0" the Simplex method visits all 2^n corners.
 */
template<typename T>
LinearProgram<T> kleeMinty(int n) {
    LinearProgram<T> lp;
    lp.n = n;
    lp.m = n;
    lp.A = Matrix<T>(lp.size(), lp.size());
    lp.b.assign(lp.size(), T{});
    lp.c.assign(lp.size(), T{});

    for (int i = 0; i < n; i++) {
        for (int j = 0; j < i; j++)
            lp.A(n + i, j) = static_cast<T>(std::ldexp(1.0, i - j + 1));
        lp.A(n + i, i) = T{1};
        lp.b[n + i] = static_cast<T>(std::pow(5.0, i + 1));
        lp.c[i] = static_cast<T>(std::ldexp(1.0, n - 1 - i));
    }
    return lp;
}

/**
 * @details The same program with the constraints and the original variables in a different order.
 * variableOrder[k] is the original index of the variable that is now at index k,
 * so a solution x of the shuffled program maps back with original[variableOrder[k]] = x[k].
 */
template<typename T>
struct ShuffledProgram {
    LinearProgram<T> lp;
    std::vector<int> variableOrder;
};

template<typename T>
ShuffledProgram<T> shuffled(const LinearProgram<T>& original, std::mt19937_64& rng) {
    const int n = original.n;
    const int size = original.size();

    // Variables 0 ... n-1 and constraints (slack variables) n ... n+m-1 are shuffled separately
    std::vector<int> order(size);
    std::iota(order.begin(), order.end(), 0);
    std::shuffle(order.begin(), order.begin() + n, rng);
    std::shuffle(order.begin() + n, order.end(), rng);

    ShuffledProgram<T> result{original, order};
    LinearProgram<T>& lp = result.lp;
    for (int i = 0; i < size; i++) {
        for (int j = 0; j < size; j++)
            lp.A(i, j) = original.A(order[i], order[j]);
        lp.b[i] = original.b[order[i]];
        lp.c[i] = original.c[order[i]];
    }
    return result;
}

// Writes the file format of listing 4, so the program can be loaded with readLinearProgram or vaja3_cli
template<typename T>
void writeLinearProgram(const LinearProgram<T>& lp, const std::string& path) {
    std::ofstream out(path);
    if (!out)
        throw std::runtime_error("Cannot write file: " + path);

    out << std::format("{} {}\n\n", lp.n, lp.m);
    for (int i = 0; i < lp.size(); i++) {
        for (int j = 0; j < lp.size(); j++)
            out << std::format("{}{}", j == 0 ? "" : " ", lp.A(i, j));
        out << '\n';
    }
    out << '\n';
    for (int i = 0; i < lp.size(); i++)
        out << std::format("{}{}", i == 0 ? "" : " ", lp.b[i]);
    out << "\n\n";
    for (int i = 0; i < lp.size(); i++)
        out << std::format("{}{}", i == 0 ? "" : " ", lp.c[i]);
    out << '\n';
}
