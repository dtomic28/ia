#pragma once

#include <algorithm>
#include <charconv>
#include <concepts>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

#include "Simplex.h" // the original header, for the shared types and printing

// Source: https://claude.ai/share/34fc0327-cf52-4732-9cba-74c08f120b37

namespace llm {

// Same types as the original, so one LinearProgram can be passed to both solvers
using ::LinearProgram;
using ::Matrix;
using ::printLinearProgram;
using ::SimplexResult;
using ::SimplexStatus;

// Same file format and errors as the original, but the file is read in one go and parsed with from_chars
template<std::floating_point T>
LinearProgram<T> readLinearProgram(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error("Cannot open file: " + path);

    in.seekg(0, std::ios::end);
    std::string text(static_cast<std::size_t>(in.tellg()), '\0');
    in.seekg(0);
    in.read(text.data(), static_cast<std::streamsize>(text.size()));

    const char* pos = text.data();
    const char* const end = pos + text.size();

    // Parses the next number and moves pos behind it, returns false at the end of file or on invalid text
    auto next = [&](auto& value) {
        while (pos != end && (*pos == ' ' || (*pos >= '\t' && *pos <= '\r')))
            ++pos;
        // from_chars doesn't accept a leading '+', operator>> does
        if (end - pos > 1 && *pos == '+' && pos[1] != '-')
            ++pos;
        const auto [ptr, error] = std::from_chars(pos, end, value);
        pos = ptr;
        return error == std::errc{};
    };
    auto readAll = [&](std::vector<T>& values, const char* name) {
        for (T& value : values)
            if (!next(value))
                throw std::runtime_error(std::string("Not enough values for ") + name + " in: " + path);
    };

    LinearProgram<T> lp;
    if (!next(lp.n) || !next(lp.m) || lp.n <= 0 || lp.m <= 0)
        throw std::runtime_error("Invalid n and m in: " + path);

    lp.A = Matrix<T>(lp.size(), lp.size());
    lp.b.assign(lp.size(), T{});
    lp.c.assign(lp.size(), T{});
    readAll(lp.A.data, "matrix A");
    readAll(lp.b, "vector b");
    readAll(lp.c, "vector c");
    return lp;
}

template<std::floating_point T>
class Simplex {
public:
    // Copies only the m x n block that holds data, the other blocks of A are zero at the start
    explicit Simplex(const LinearProgram<T>& lp)
        : n(lp.n), m(lp.m), width(static_cast<std::size_t>(lp.n) + 1), initial((static_cast<std::size_t>(lp.m) + 1) * width) {
        for (int r = 0; r < m; r++) {
            T* row = initial.data() + r * width;
            for (int s = 0; s < n; s++)
                row[s] = lp.A(n + r, s);
            row[n] = lp.b[n + r];
        }
        // Objective is stored as one more row, its last cell holds -v
        T* objective = initial.data() + m * width;
        for (int s = 0; s < n; s++)
            objective[s] = lp.c[s];

        for (const T& value : lp.b)
            if (value < T{})
                feasible = false;
    }

    SimplexResult<T> solve() {
        if (!initialize())
            return {SimplexStatus::infeasible, {}, T{}};

        int e;
        while ((e = chooseEntering()) != noIndex) {
            const int l = chooseLeaving(e);
            if (l == noIndex)
                return {SimplexStatus::unbounded, {}, T{}};

            // z didn't move: after too many such pivots in a row we may be cycling, so switch to Bland's rule
            // until z improves again
            const bool degenerate = rowPtr(l)[n] <= epsilon;
            degeneratePivots = degenerate ? degeneratePivots + 1 : 0;
            useBland = degeneratePivots > maxDegeneratePivots;

            pivot(l, e);
        }
        return buildResult();
    }

    int pivotCount() const { return pivots; }

private:
    static constexpr int noIndex = -1;
    static constexpr int maxDegeneratePivots = 50;
    // Values this close to 0 are treated as rounding error
    static constexpr T epsilon = std::is_same_v<T, float> ? T(1e-5) : T(1e-9);

    int n;
    int m;
    std::size_t width;      // n coefficients + 1 cell for b
    std::vector<T> initial; // starting tableau, kept so solve() can be called again
    bool feasible = true;

    std::vector<T> tableau; // rows 0..m-1: constraints | b, row m: c | -v
    std::vector<int> N;     // N[s] = variable that belongs to column s
    std::vector<int> B;     // B[r] = variable that belongs to row r
    int pivots = 0;
    int degeneratePivots = 0;
    bool useBland = false;

    T* rowPtr(int r) { return tableau.data() + r * width; }
    const T* rowPtr(int r) const { return tableau.data() + r * width; }

    bool initialize() {
        pivots = 0;
        degeneratePivots = 0;
        useBland = false;
        if (!feasible)
            return false;

        tableau = initial;
        N.resize(n);
        B.resize(m);
        for (int s = 0; s < n; s++)
            N[s] = s;
        for (int r = 0; r < m; r++)
            B[r] = n + r;
        return true;
    }

    // Column with the largest c (Dantzig), or the one with the smallest variable index (Bland)
    int chooseEntering() const {
        const T* c = rowPtr(m);
        int best = noIndex;
        for (int s = 0; s < n; s++) {
            if (c[s] <= epsilon)
                continue;
            if (best == noIndex || (useBland ? N[s] < N[best] : c[s] > c[best]))
                best = s;
        }
        return best;
    }

    // Row with the smallest b / a, only rows with a > 0 limit the entering variable
    int chooseLeaving(int e) const {
        int best = noIndex;
        T minDelta = std::numeric_limits<T>::infinity();
        T bestPivot{};
        for (int r = 0; r < m; r++) {
            const T* row = rowPtr(r);
            const T a = row[e];
            if (a <= epsilon)
                continue;
            // b can end up slightly below 0 because of rounding
            const T delta = std::max(row[n], T{}) / a;
            // On a tie: Bland needs the smallest index, otherwise the larger pivot is numerically safer
            const bool winsTie = delta == minDelta && best != noIndex && (useBland ? B[r] < B[best] : a > bestPivot);
            if (delta < minDelta || winsTie) {
                minDelta = delta;
                bestPivot = a;
                best = r;
            }
        }
        return best;
    }

    // Swaps the variables of row l and column e in place
    void pivot(int l, int e) {
        T* pivotRow = rowPtr(l);

        // Solve row l for x_e. Column e now belongs to x_l, whose coefficient is 1 / pivot
        const T inverse = T{1} / pivotRow[e];
        pivotRow[e] = T{1};
        for (std::size_t j = 0; j < width; j++)
            pivotRow[j] *= inverse;

        // Substitute into all other rows. b, c and v are part of the tableau, so they need no separate code
        for (int r = 0; r <= m; r++) {
            if (r == l)
                continue;
            T* row = rowPtr(r);
            const T factor = row[e];
            if (factor == T{}) // x_e isn't in this row, nothing changes
                continue;
            row[e] = T{};
            subtractScaled(row, pivotRow, factor, width);
        }

        std::swap(N[e], B[l]);
        pivots++;
    }

    // row -= factor * pivotRow. Contiguous and without branches, so the compiler can vectorize it
    static void subtractScaled(T* row, const T* pivotRow, T factor, std::size_t count) {
        for (std::size_t j = 0; j < count; j++)
            row[j] -= factor * pivotRow[j];
    }

    // Basic variables take their b value, non-basic ones are 0
    SimplexResult<T> buildResult() const {
        SimplexResult<T> result;
        result.x.assign(static_cast<std::size_t>(n) + m, T{});
        for (int r = 0; r < m; r++)
            result.x[B[r]] = rowPtr(r)[n];
        result.z = -rowPtr(m)[n];
        return result;
    }
};

} // namespace llm