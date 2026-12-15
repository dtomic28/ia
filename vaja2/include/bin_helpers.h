#pragma once

// Arbitrary precision, so a whole file can be one number and shares never overflow.
// With USE_GMP the same code runs on the GMP backend instead.
#ifdef USE_GMP
#include <boost/multiprecision/gmp.hpp>
#else
#include <boost/multiprecision/cpp_int.hpp>
#endif
// Floating point with more digits, to see how listing 2 behaves with more precision
#include <boost/multiprecision/cpp_bin_float.hpp>

// Boost functions are written as mp::name, so they are easy to tell apart from ours
namespace mp = boost::multiprecision;

#ifdef USE_GMP
using cpp_int = mp::mpz_int;
#else
using mp::cpp_int;
#endif

// 50 and 100 decimal digits, about 166 and 332 bits of mantissa (float has 24, double 53)
using mp::cpp_bin_float_50;
using mp::cpp_bin_float_100;
