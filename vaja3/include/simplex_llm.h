#pragma once

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

#include "simplex.h"

// Simplex method improved by an LLM, same interface as Simplex<T> from simplex.h:
//   llm::Simplex<double> solver(lp);
//   SimplexResult<double> result = solver.solve();
namespace llm {

/**
 * @details Changes compared to simplex.h:
 *
 * Time:
 *   - compact m x n tableau instead of (n+m) x (n+m): row i is constraint i, column j is the j-th non-basic variable,
 *     basis[i] and nonBasis[j] say which variable sits there. No zero rows or columns, rows are contiguous in memory,
 *     so the pivot is one "row_i -= factor * row_l" loop the compiler can vectorize
 *   - rows that don't contain the entering variable (factor == 0) are skipped
 *   - Dantzig's rule: the entering variable has the largest c[e], which usually needs fewer pivots than the first c[e] > 0
 *
 * Numerical stability:
 *   - rows and columns are scaled by powers of 2 before solving, so the largest value in each is between 1 and 2;
 *     powers of 2 only change the exponent, so the scaling itself adds no rounding error
 *   - comparisons with a tolerance instead of exactly 0, so values like 1e-17 left over from rounding
 *     don't become entering variables or pivot elements
 *   - when the ratio test is (almost) tied, the row with the largest pivot element is chosen, dividing by a larger
 *     number amplifies rounding errors less
 *   - after many degenerate pivots in a row (z doesn't change) it switches to Bland's rule, which can't cycle
 */
template<typename T>
class Simplex {
public:
    explicit Simplex(const LinearProgram<T>& lp) : lp(lp), m(lp.m), n(lp.n) {}

    SimplexResult<T> solve() {
        if (!initialize())
            return {SimplexStatus::infeasible, {}, T{}};

        scale();

        int e;
        while ((e = chooseEntering()) != noIndex) {
            const int l = chooseLeaving(e);
            if (l == noIndex)
                return {SimplexStatus::unbounded, {}, T{}};
            pivot(l, e);
        }
        return buildResult();
    }

    int pivotCount() const { return pivots; }

private:
    static constexpr int noIndex = -1;
    // Values closer to 0 than this are treated as 0: 1024 units of rounding, ~2e-13 for double and ~1e-4 for float
    static constexpr T tolerance = std::numeric_limits<T>::epsilon() * 1024;

    const LinearProgram<T> lp;
    int m = 0;
    int n = 0;

    Matrix<T> tableau;          // m x n
    std::vector<T> b;           // m, value of the basic variable in each row
    std::vector<T> c;           // n, objective coefficient of each non-basic column
    std::vector<int> basis;     // m, variable in row i (0 ... n+m-1, like in simplex.h)
    std::vector<int> nonBasis;  // n, variable in column j
    std::vector<int> rowExponent;    // row i was divided by 2^rowExponent[i]
    std::vector<int> columnExponent; // column j (variable j) was divided by 2^columnExponent[j]
    T v{};
    int pivots = 0;
    int degenerateStreak = 0;

    // Same check as listing 3, then the slack form is copied into the compact tableau
    bool initialize() {
        for (const T& value : lp.b)
            if (value < T{})
                return false;

        tableau = Matrix<T>(m, n);
        b.assign(m, T{});
        c.assign(n, T{});
        basis.resize(m);
        nonBasis.resize(n);
        for (int i = 0; i < m; i++) {
            for (int j = 0; j < n; j++)
                tableau(i, j) = lp.A(n + i, j);
            b[i] = lp.b[n + i];
            basis[i] = n + i;
        }
        for (int j = 0; j < n; j++) {
            c[j] = lp.c[j];
            nonBasis[j] = j;
        }
        v = T{};
        pivots = 0;
        degenerateStreak = 0;
        return true;
    }

    // Exponent k so that value / 2^k is in [1, 2), 0 for 0
    static int exponentOf(T value) {
        return value == T{} ? 0 : std::ilogb(value);
    }

    /**
     * @details Rows first (constraint i and b[i] divided by 2^k, slack x_(n+i) is divided too),
     * then columns (variable x_j multiplied by 2^k, so its column and c[j] are divided by 2^k).
     * buildResult() undoes both on the solution, z doesn't change.
     * Multiplying by 2^-k is exact like std::ldexp, but much faster, and both passes go through memory row by row.
     */
    void scale() {
        rowExponent.assign(m, 0);
        for (int i = 0; i < m; i++) {
            T* row = &tableau(i, 0);
            T largest{};
            for (int j = 0; j < n; j++)
                largest = std::max(largest, std::abs(row[j]));
            rowExponent[i] = exponentOf(largest);
            const T factor = std::ldexp(T{1}, -rowExponent[i]);
            for (int j = 0; j < n; j++)
                row[j] *= factor;
            b[i] *= factor;
        }

        std::vector<T> largest(n, T{});
        for (int i = 0; i < m; i++)
            for (int j = 0; j < n; j++)
                largest[j] = std::max(largest[j], std::abs(tableau(i, j)));

        columnExponent.assign(n, 0);
        std::vector<T> factor(n);
        for (int j = 0; j < n; j++) {
            columnExponent[j] = exponentOf(largest[j]);
            factor[j] = std::ldexp(T{1}, -columnExponent[j]);
            c[j] *= factor[j];
        }
        for (int i = 0; i < m; i++) {
            T* row = &tableau(i, 0);
            for (int j = 0; j < n; j++)
                row[j] *= factor[j];
        }
    }

    bool useBlandsRule() const { return degenerateStreak > m + n; }

    // Column of the entering variable: largest c (Dantzig), or the smallest variable index with c > 0 (Bland)
    int chooseEntering() const {
        int best = noIndex;
        for (int j = 0; j < n; j++) {
            if (c[j] <= tolerance)
                continue;
            if (best == noIndex)
                best = j;
            else if (useBlandsRule() ? nonBasis[j] < nonBasis[best] : c[j] > c[best])
                best = j;
        }
        return best;
    }

    /**
     * @details Row of the leaving variable. First the smallest ratio b[i] / tableau(i, e) over rows with a pivot element
     * above the tolerance, then among the rows within the tolerance of it the one with the largest pivot element
     * (with Bland's rule the smallest variable index instead).
     */
    int chooseLeaving(int e) const {
        T minRatio = std::numeric_limits<T>::infinity();
        for (int i = 0; i < m; i++)
            if (tableau(i, e) > tolerance)
                minRatio = std::min(minRatio, std::max(b[i], T{}) / tableau(i, e));
        if (minRatio == std::numeric_limits<T>::infinity())
            return noIndex;

        const T limit = minRatio + tolerance * (1 + minRatio);
        int best = noIndex;
        for (int i = 0; i < m; i++) {
            if (tableau(i, e) <= tolerance || std::max(b[i], T{}) / tableau(i, e) > limit)
                continue;
            if (best == noIndex)
                best = i;
            else if (useBlandsRule() ? basis[i] < basis[best] : tableau(i, e) > tableau(best, e))
                best = i;
        }
        return best;
    }

    // tableau(l, :) -= ... in one contiguous loop, column e takes over the leaving variable
    void pivot(int l, int e) {
        const int columns = n;
        T* pivotRow = &tableau(l, 0);
        const T pivotValue = pivotRow[e];

        // Row l solved for the entering variable, column e now belongs to the leaving one
        pivotRow[e] = T{1};
        for (int j = 0; j < columns; j++)
            pivotRow[j] /= pivotValue;
        b[l] /= pivotValue;

        // Every other row: row_i -= factor * row_l, column e gets -factor / pivotValue the same way
        for (int i = 0; i < m; i++) {
            if (i == l)
                continue;
            T* row = &tableau(i, 0);
            const T factor = row[e];
            if (factor == T{})
                continue;
            row[e] = T{};
            for (int j = 0; j < columns; j++)
                row[j] -= factor * pivotRow[j];
            b[i] -= factor * b[l];
            if (b[i] < T{} && b[i] > -tolerance)
                b[i] = T{};
        }

        // Objective: the same substitution, plus for v
        const T factor = c[e];
        c[e] = T{};
        for (int j = 0; j < columns; j++)
            c[j] -= factor * pivotRow[j];
        v += factor * b[l];

        degenerateStreak = b[l] <= tolerance ? degenerateStreak + 1 : 0;
        std::swap(basis[l], nonBasis[e]);
        pivots++;
    }

    // Values of all n+m variables in the original order and units, like simplex.h returns them
    SimplexResult<T> buildResult() const {
        SimplexResult<T> result;
        result.x.assign(lp.size(), T{});
        for (int i = 0; i < m; i++) {
            const int variable = basis[i];
            if (variable < n)
                result.x[variable] = std::ldexp(b[i], -columnExponent[variable]);
            else
                result.x[variable] = std::ldexp(b[i], rowExponent[variable - n]);
        }
        result.z = v;
        return result;
    }
};

} // namespace llm
