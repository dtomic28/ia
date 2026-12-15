#pragma once

#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <type_traits>
#include <vector>

#include "bin_helpers.h"
#include "lcg.h"

// Super-Duper LCG from the previous assignment
inline LCG SuperDuper{1ull << 32, 69069, 1, 0};

inline void resetSuperDuper(uint64_t seed) {
    SuperDuper = LCG{1ull << 32, 69069, 1, seed};
}

// Coefficients a1 ... a(k-1) are drawn from [1, 2^32 - 1], as in listing 1
inline constexpr uint64_t maxCoefficient = 0xFFFFFFFFull;

struct Share {
    uint32_t x;
    cpp_int y;
};

/**
 * @details a0 = secret, a1 ... a(k-1) random non-zero numbers from [1, maxA].
 * The result has k coefficients, a[i] belongs to x^i.
 */
inline std::vector<cpp_int> randomPolynomial(const cpp_int& secret, uint32_t k, LCG& lcg,
                                             uint64_t maxA = maxCoefficient) {
    std::vector<cpp_int> a(k);
    a[0] = secret;
    for (uint32_t i = 1; i < k; i++)
        a[i] = lcg.getRandom(1, maxA);
    return a;
}

// f(x) = a0 + a1 x + ... + a(k-1) x^(k-1), evaluated with Horner's rule
inline void evaluate(const std::vector<cpp_int>& a, uint32_t x, cpp_int& result) {
    result = a.back();
    for (size_t i = a.size() - 1; i-- > 0;) {
        result *= x;
        result += a[i];
    }
}

inline void checkParameters(uint32_t k, uint32_t n) {
    if (k < 1 || k > n)
        throw std::invalid_argument("k must be between 1 and n");
}

// Listing 1: shares <x, f(x)> for x = 1 ... n
inline std::vector<Share> split(const cpp_int& secret, uint32_t k, uint32_t n, LCG& lcg,
                                uint64_t maxA = maxCoefficient) {
    checkParameters(k, n);
    const std::vector<cpp_int> a = randomPolynomial(secret, k, lcg, maxA);
    std::vector<Share> shares(n);
    for (uint32_t x = 1; x <= n; x++) {
        shares[x - 1].x = x;
        evaluate(a, x, shares[x - 1].y);
    }
    return shares;
}

inline void checkDistinct(const std::vector<uint32_t>& xs) {
    for (size_t i = 0; i < xs.size(); i++)
        for (size_t j = i + 1; j < xs.size(); j++)
            if (xs[i] == xs[j])
                throw std::invalid_argument("two shares have the same x = " + std::to_string(xs[i]));
}

/**
 * @details The parts of listing 3 that only depend on the x values:
 * S = (sum of y_j * weights[j]) / downGlobal, where weights[j] = up_j * (downGlobal / downLocal_j).
 * Splitting a file by bytes uses the same x values for every byte, so they are computed once.
 */
struct RobustWeights {
    std::vector<cpp_int> weights;
    cpp_int downGlobal;
};

inline RobustWeights robustWeights(const std::vector<uint32_t>& xs) {
    if (xs.empty())
        throw std::invalid_argument("at least one share is needed");
    checkDistinct(xs);
    const size_t k = xs.size();

    std::vector<cpp_int> downLocal(k, 1);
    std::vector<cpp_int> up(k, 1);
    RobustWeights result{std::vector<cpp_int>(k), cpp_int(1)};
    for (size_t j = 0; j < k; j++) {
        for (size_t i = 0; i < k; i++) {
            if (i == j)
                continue;
            up[j] *= xs[i];
            downLocal[j] *= cpp_int(xs[i]) - cpp_int(xs[j]);
        }
        result.downGlobal *= downLocal[j];
    }
    for (size_t j = 0; j < k; j++)
        result.weights[j] = up[j] * (result.downGlobal / downLocal[j]);
    return result;
}

/**
 * @details The numerator is always divisible by downGlobal when the shares lie on one polynomial,
 * so a remainder means they don't belong together.
 */
template <typename GetY>
inline bool combine(const RobustWeights& w, GetY&& getY, cpp_int& secret, cpp_int& remainder) {
    // divide_qr gives wrong results when the quotient is also the numerator, so the sum has its own variable.
    // It is reused between calls, splitting by bytes calls this for every byte.
    thread_local cpp_int sum;
    sum = 0;
    for (size_t j = 0; j < w.weights.size(); j++)
        sum += getY(j) * w.weights[j];
    mp::divide_qr(sum, w.downGlobal, secret, remainder);
    return remainder == 0;
}

// Listing 3: reconstruction with integers only
inline cpp_int reconstructRobust(const std::vector<Share>& shares) {
    std::vector<uint32_t> xs;
    for (const Share& share : shares)
        xs.push_back(share.x);
    const RobustWeights w = robustWeights(xs);

    cpp_int secret, remainder;
    if (!combine(w, [&](size_t j) -> const cpp_int& { return shares[j].y; }, secret, remainder))
        throw std::runtime_error("the shares don't lie on one polynomial");
    return secret;
}

/**
 * @details Listing 2: every fraction x_i / (x_i - x_j) is computed in floating point.
 * The assignment asks for 32-bit floats, Real can also be double, cpp_bin_float_50 or cpp_bin_float_100.
 */
template <typename Real = float>
inline Real reconstructNaive(const std::vector<Share>& shares) {
    Real secret = 0;
    for (size_t j = 0; j < shares.size(); j++) {
        Real term = shares[j].y.template convert_to<Real>();
        for (size_t i = 0; i < shares.size(); i++) {
            if (i == j)
                continue;
            const Real xi = shares[i].x;
            const Real xj = shares[j].x;
            term *= xi / (xi - xj);
        }
        secret += term;
    }
    return secret;
}

// Whether the result of listing 2, rounded to the nearest integer, is the secret
template <typename Real>
inline bool roundsTo(const Real& value, const cpp_int& secret) {
    if constexpr (std::is_floating_point_v<Real>) {
        return std::isfinite(value) && cpp_int(std::nearbyint(static_cast<double>(value))) == secret;
    } else {
        return mp::isfinite(value) && mp::round(value).template convert_to<cpp_int>() == secret;
    }
}
