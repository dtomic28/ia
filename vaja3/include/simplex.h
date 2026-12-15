#pragma once

#include <format>
#include <fstream>
#include <iostream>
#include <limits>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

// Indices are 0-based in code: x1 from the PDF is index 0, x6 is index 5. Only printing adds 1 back.

// Dense matrix stored row by row in one vector
template<typename T>
struct Matrix {
    int rows = 0;
    int cols = 0;
    std::vector<T> data;

    Matrix() = default;
    Matrix(int rows, int cols) : rows(rows), cols(cols), data(static_cast<size_t>(rows) * cols, T{}) {}

    T& operator()(int i, int j) { return data[static_cast<size_t>(i) * cols + j]; }
    const T& operator()(int i, int j) const { return data[static_cast<size_t>(i) * cols + j]; }

    std::span<const T> row(int i) const { return {data.data() + static_cast<size_t>(i) * cols, static_cast<size_t>(cols)}; }
};

/**
 * @details Linear program in slack form, laid out like in the PDF:
 * A is (n+m) x (n+m), rows belong to basic variables, columns to non-basic ones,
 * b and c have n+m entries.
 */
template<typename T>
struct LinearProgram {
    int n = 0; // original variables
    int m = 0; // constraints (slack variables)
    Matrix<T> A;
    std::vector<T> b;
    std::vector<T> c;

    int size() const { return n + m; }
};

enum class SimplexStatus {
    optimal,
    unbounded,  // "Neomejen program"
    infeasible, // "Negativna vrednost v vektorju b"
};

template<typename T>
struct SimplexResult {
    SimplexStatus status = SimplexStatus::optimal;
    std::vector<T> x; // values of all n+m variables
    T z{};            // maximum of the objective function
};

template<typename T>
void readValues(std::istream& in, std::vector<T>& values, const std::string& name, const std::string& path) {
    for (T& value : values)
        if (!(in >> value))
            throw std::runtime_error("Not enough values for " + name + " in: " + path);
}

// Listing 4: "n m", then A (n+m rows), then b, then c. Anything after c is ignored.
template<typename T>
LinearProgram<T> readLinearProgram(const std::string& path) {
    std::ifstream in(path);
    if (!in)
        throw std::runtime_error("Cannot open file: " + path);

    LinearProgram<T> lp;
    if (!(in >> lp.n >> lp.m) || lp.n <= 0 || lp.m <= 0)
        throw std::runtime_error("Invalid n and m in: " + path);

    const int size = lp.size();
    lp.A = Matrix<T>(size, size);
    lp.b.assign(size, T{});
    lp.c.assign(size, T{});

    readValues(in, lp.A.data, "matrix A", path);
    readValues(in, lp.b, "vector b", path);
    readValues(in, lp.c, "vector c", path);
    return lp;
}

// One line: a label, then every value right-aligned in a column of 10
inline void printValues(std::ostream& out, std::string_view label, const std::ranges::range auto& values) {
    out << std::format("{:<4}", label);
    for (const auto& value : values)
        out << std::format("{:>10.4g}", value);
    out << '\n';
}

template<typename T>
void printLinearProgram(const LinearProgram<T>& lp, std::ostream& out = std::cout) {
    out << std::format("n = {}, m = {}\n\n", lp.n, lp.m);
    for (int i = 0; i < lp.size(); i++)
        printValues(out, i == 0 ? "A =" : "", lp.A.row(i));
    out << '\n';
    printValues(out, "b =", lp.b);
    printValues(out, "c =", lp.c);
    out << '\n';
}

/**
 * @details Solves a linear program in slack form with the Simplex method (listings 1-3).
 * The state (A, b, c, N, B, v) lives in the class, so every step only needs the two indices
 * it works on: e (entering, non-basic) and l (leaving, basic).
 *
 * The pivot works in place instead of building new copies, which is safe because of an
 * invariant visible in every matrix in the PDF:
 *   - rows of A and entries of b of NON-basic variables are always 0
 *   - columns of A and entries of c of BASIC variables are always 0
 *
 *   Simplex<double> solver(lp);
 *   SimplexResult<double> result = solver.solve();
 */
template<typename T>
class Simplex {
public:
    explicit Simplex(const LinearProgram<T>& lp) : lp(lp) {}

    // Listing 1
    SimplexResult<T> solve() {
        if (!initialize())
            return {SimplexStatus::infeasible, {}, T{}};

        int e;
        while ((e = chooseEntering()) != noIndex) {
            const int l = chooseLeaving(e);
            if (l == noIndex)
                return {SimplexStatus::unbounded, {}, T{}};
            pivot(l, e);
        }
        return buildResult();
    }

    // Pivots done by the last solve(), the running time depends mostly on this
    int pivotCount() const { return pivots; }

private:
    static constexpr int noIndex = -1;

    const LinearProgram<T> lp;
    Matrix<T> A;
    std::vector<T> b;
    std::vector<T> c;
    std::vector<int> N; // non-basic variables
    std::vector<int> B; // basic variables
    T v{};              // current value of the objective function
    int pivots = 0;

    // Listing 3: N = {1 ... n}, B = {n+1 ... n+m}, v = 0. Fails when b has a negative value.
    bool initialize() {
        for (const T& value : lp.b)
            if (value < T{})
                return false;

        A = lp.A;
        b = lp.b;
        c = lp.c;
        N.clear();
        B.clear();
        for (int i = 0; i < lp.n; i++)
            N.push_back(i);
        for (int i = lp.n; i < lp.size(); i++)
            B.push_back(i);
        v = T{};
        pivots = 0;
        return true;
    }

    // First e in N with c[e] > 0, or noIndex when z can't be improved anymore
    int chooseEntering() const {
        for (int e : N)
            if (c[e] > T{})
                return e;
        return noIndex;
    }

    /**
     * @details l in B with the smallest delta = b[l] / A(l, e). Rows with A(l, e) <= 0 don't limit x_e,
     * their delta is infinity. Returns noIndex when every delta is infinity, the program is then unbounded.
     */
    int chooseLeaving(int e) const {
        int l = noIndex;
        T minDelta = std::numeric_limits<T>::infinity();
        for (int i : B) {
            if (A(i, e) <= T{})
                continue;
            const T delta = b[i] / A(i, e);
            if (delta < minDelta) {
                minDelta = delta;
                l = i;
            }
        }
        return l;
    }

    // Listing 2: x_e enters the basis, x_l leaves it
    void pivot(int l, int e) {
        solveRowForEntering(l, e);
        substituteIntoRows(l, e);
        substituteIntoObjective(e);
        swapBasis(l, e);
        pivots++;
    }

    /**
     * @details Solves row l for x_e and stores it as row e (empty until now):
     *   b[e] = b[l] / A(l, e),  A(e, j) = A(l, j) / A(l, e),  A(e, l) = 1 / A(l, e)
     * Then row l is cleared, x_l is no longer basic.
     */
    void solveRowForEntering(int l, int e) {
        const T pivotValue = A(l, e);
        b[e] = b[l] / pivotValue;
        for (int j : N)
            if (j != e)
                A(e, j) = A(l, j) / pivotValue;
        A(e, l) = T{1} / pivotValue;

        for (int j = 0; j < lp.size(); j++)
            A(l, j) = T{};
        b[l] = T{};
    }

    /**
     * @details Substitutes the new x_e into every other constraint row:
     *   b[i] -= A(i, e) * b[e],  A(i, j) -= A(i, e) * A(e, j)
     * Column l was empty, so it needs no special case. Column e is cleared, x_e is basic now.
     */
    void substituteIntoRows(int l, int e) {
        for (int i : B) {
            if (i == l)
                continue;
            const T factor = A(i, e);
            b[i] -= factor * b[e];
            for (int j : N)
                if (j != e)
                    A(i, j) -= factor * A(e, j);
            A(i, l) -= factor * A(e, l);
            A(i, e) = T{};
        }
    }

    /**
     * @details The same substitution in z = v + sum c[j] * x_j:
     *   v += c[e] * b[e],  c[j] -= c[e] * A(e, j)
     * Plus for v, because v is added in z while b is subtracted in the rows.
     */
    void substituteIntoObjective(int e) {
        const T factor = c[e];
        v += factor * b[e];
        for (int j = 0; j < lp.size(); j++)
            if (j != e)
                c[j] -= factor * A(e, j);
        c[e] = T{};
    }

    // N = N - {e} + {l},  B = B - {l} + {e}
    void swapBasis(int l, int e) {
        for (int& j : N)
            if (j == e)
                j = l;
        for (int& i : B)
            if (i == l)
                i = e;
    }

    // Basic variables take their b value, non-basic ones are 0
    SimplexResult<T> buildResult() const {
        SimplexResult<T> result;
        result.x.assign(lp.size(), T{});
        for (int i : B)
            result.x[i] = b[i];
        result.z = v;
        return result;
    }
};
