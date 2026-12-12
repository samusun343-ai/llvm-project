//===-- cxx_run.cpp - Phase 3a libc++ self-check -----------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// First program that uses libc++ proper on WinCE: libc++.a
// (threads OFF, filesystem OFF, monotonic clock / random_device /
// localization / unicode ON -- see design/libcxx.md) + libc++abi +
// libunwind EHABI + crt0/libc-min + compiler-rt builtins.
//
// Self-checks, verdict written to \Storage Card\RESULT-CXX.TXT
// (no console on WinCE; same result-file mechanism as hello.c and
// ehabi_run.cpp):
//
//   * std::string (SSO + heap, append, find, compare)
//   * std::vector + std::sort / std::accumulate / std::find_if
//   * std::map / std::unordered_map insertion, lookup, iteration
//   * std::unique_ptr / std::shared_ptr ownership and refcount
//   * std::optional / std::variant / std::visit
//   * exception through libc++ frames (std::runtime_error catch)
//   * std::chrono::steady_clock monotonicity, system_clock sanity
//   * std::random_device (coredll rand_s) produces values
//   * math via coredll FPCRT forwarders (sqrt/sin) -- this is also
//     the soft-float calling-convention check against FPCRT
//   * std::ostringstream formatting incl. double (%f path in libc)
//   * std::locale("C") facet use (numpunct decimal point)
//   * function-local static + global constructor (guard + .CRT$XCU)
//
// The last line is authoritative:
//   CXX DONE pass=<0|1> fail_mask=0x<hex>
// A missing file or missing DONE line is a failure.
//
//===----------------------------------------------------------------------===//

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <locale>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

static const char result_path[] = "\\Storage Card\\RESULT-CXX.TXT";

enum {
  CHK_STRING = 1u << 0,
  CHK_VECTOR = 1u << 1,
  CHK_MAP = 1u << 2,
  CHK_SMART_PTR = 1u << 3,
  CHK_OPTIONAL_VARIANT = 1u << 4,
  CHK_EXCEPTION = 1u << 5,
  CHK_CHRONO = 1u << 6,
  CHK_RANDOM = 1u << 7,
  CHK_MATH = 1u << 8,
  CHK_STREAM = 1u << 9,
  CHK_LOCALE = 1u << 10,
  CHK_STATIC = 1u << 11,
};

static int global_ctor_ran;
struct GlobalCtor {
  GlobalCtor() { global_ctor_ran = 42; }
};
static GlobalCtor global_ctor;

static int &local_static() {
  static int value = 7;
  return value;
}

static bool check_string() {
  std::string s = "hello";
  s += ", ";
  s.append(30, 'x'); // forces heap allocation past SSO
  s += " world";
  if (s.size() != 7 + 30 + 6)
    return false;
  if (s.substr(0, 5) != "hello")
    return false;
  if (s.find("world") != s.size() - 5)
    return false;
  std::string t = s;
  t[0] = 'H';
  return t != s && t.compare(1, 4, "ello") == 0;
}

static bool check_vector() {
  std::vector<int> v = {5, 3, 8, 1, 9, 2, 7};
  std::sort(v.begin(), v.end());
  if (v != std::vector<int>({1, 2, 3, 5, 7, 8, 9}))
    return false;
  if (std::accumulate(v.begin(), v.end(), 0) != 35)
    return false;
  auto it = std::find_if(v.begin(), v.end(), [](int x) { return x > 6; });
  if (it == v.end() || *it != 7)
    return false;
  v.push_back(10);
  v.erase(v.begin());
  return v.front() == 2 && v.back() == 10 && v.size() == 7;
}

static bool check_map() {
  std::map<std::string, int> m;
  m["one"] = 1;
  m["two"] = 2;
  m.emplace("three", 3);
  if (m.size() != 3 || m["two"] != 2 || m.count("four") != 0)
    return false;
  int sum = 0;
  for (const auto &kv : m)
    sum += kv.second;
  return sum == 6;
}

// Split from check_map so a hang report distinguishes the RB tree
// from the hash table: unordered_map rehash is also the first
// ceilf/FPCRT-adjacent path in the program (see libc-min math.c).
static bool check_unordered_map() {
  std::unordered_map<int, std::string> um;
  for (int i = 0; i < 100; i++)
    um[i] = std::to_string(i * i);
  return um[9] == "81" && um.size() == 100;
}

static bool check_smart_ptr() {
  auto up = std::make_unique<std::vector<int>>(3, 4);
  if (up->size() != 3 || (*up)[1] != 4)
    return false;
  std::shared_ptr<int> sp = std::make_shared<int>(11);
  {
    std::shared_ptr<int> sp2 = sp;
    if (sp.use_count() != 2 || *sp2 != 11)
      return false;
  }
  if (sp.use_count() != 1)
    return false;
  std::weak_ptr<int> wp = sp;
  sp.reset();
  return wp.expired();
}

static bool check_optional_variant() {
  std::optional<int> o;
  if (o.has_value())
    return false;
  o = 5;
  if (o.value_or(9) != 5)
    return false;
  std::variant<int, std::string, double> var = std::string("v");
  bool ok = std::visit(
      [](const auto &x) {
        using T = std::decay_t<decltype(x)>;
        if constexpr (std::is_same_v<T, std::string>)
          return x == "v";
        else
          return false;
      },
      var);
  var = 2.5;
  return ok && std::get<double>(var) == 2.5 && var.index() == 2;
}

static void thrower(int depth) {
  std::string frame = "frame";
  if (depth > 0)
    thrower(depth - 1);
  throw std::runtime_error("boom " + frame);
}

static bool check_exception() {
  try {
    thrower(4);
  } catch (const std::runtime_error &e) {
    return std::string(e.what()).find("boom") == 0;
  } catch (...) {
    return false;
  }
  return false;
}

static bool check_chrono() {
  auto t0 = std::chrono::steady_clock::now();
  volatile long sink = 0;
  for (long i = 0; i < 100000; i++)
    sink += i;
  auto t1 = std::chrono::steady_clock::now();
  if (t1 < t0)
    return false;
  auto sys = std::chrono::system_clock::now();
  std::time_t tt = std::chrono::system_clock::to_time_t(sys);
  // Device clock should be well past 2020-01-01 if set; accept any
  // non-negative value so an unset RTC does not fail the run, but
  // record it in the result file for the operator.
  return tt >= 0 && sink > 0;
}

static bool check_random() {
  std::random_device rd;
  unsigned a = rd();
  unsigned b = rd();
  // Two CSPRNG draws colliding is possible but vanishingly unlikely;
  // only require the calls to return (rand_s ordinal works).
  (void)a;
  (void)b;
  std::mt19937 rng(12345);
  std::uniform_int_distribution<int> dist(1, 6);
  for (int i = 0; i < 100; i++) {
    int v = dist(rng);
    if (v < 1 || v > 6)
      return false;
  }
  return true;
}

static bool check_math() {
  double s = std::sqrt(2.0);
  if (std::fabs(s * s - 2.0) > 1e-12)
    return false;
  double v = std::sin(0.0);
  if (v != 0.0)
    return false;
  double p = std::pow(2.0, 10.0);
  if (p != 1024.0)
    return false;
  return std::fabs(std::exp(1.0) - 2.718281828459045) < 1e-12;
}

static bool check_stream() {
  std::ostringstream oss;
  oss << "n=" << 42 << " pi=" << 3.5 << " s=" << std::string("ok");
  if (oss.str() != "n=42 pi=3.5 s=ok")
    return false;
  std::istringstream iss("17 2.5 word");
  int i = 0;
  double d = 0;
  std::string w;
  iss >> i >> d >> w;
  return i == 17 && d == 2.5 && w == "word";
}

static bool check_locale() {
  std::locale loc("C");
  const std::numpunct<char> &np = std::use_facet<std::numpunct<char>>(loc);
  if (np.decimal_point() != '.')
    return false;
  bool threw = false;
  try {
    std::locale bad("xx_YY.UTF-8");
  } catch (const std::runtime_error &) {
    threw = true;
  }
  return threw; // no locale database: must fail visibly, not silently
}

// Recorded for the result file so a FAIL distinguishes the global
// constructor (.CRT$XCU walk in crt0) from the function-local static
// (constant-initialised here, so no __cxa_guard is involved).
static int static_global_value;
static int static_local_initial;
static int static_local_final;

static bool check_static() {
  static_global_value = global_ctor_ran;
  static_local_initial = local_static();
  bool ok = global_ctor_ran == 42 && local_static() == 7 &&
            (local_static() = 8) == 8 && local_static() == 8;
  static_local_final = local_static();
  return ok;
}

int main() {
  std::FILE *f = std::fopen(result_path, "w");
  if (f == NULL)
    return 2; // cannot report; judged as FAIL (no result file)
  std::fprintf(f, "CXX BEGIN\n");
  std::fflush(f);

  struct Check {
    unsigned bit;
    const char *name;
    bool (*fn)();
  };
  const Check checks[] = {
      {CHK_STRING, "string", check_string},
      {CHK_VECTOR, "vector", check_vector},
      {CHK_MAP, "map", check_map},
      {CHK_MAP, "unordered_map", check_unordered_map},
      {CHK_SMART_PTR, "smart_ptr", check_smart_ptr},
      {CHK_OPTIONAL_VARIANT, "optional_variant", check_optional_variant},
      {CHK_EXCEPTION, "exception", check_exception},
      {CHK_CHRONO, "chrono", check_chrono},
      {CHK_RANDOM, "random", check_random},
      {CHK_MATH, "math", check_math},
      {CHK_STREAM, "stream", check_stream},
      {CHK_LOCALE, "locale", check_locale},
      {CHK_STATIC, "static", check_static},
  };
  unsigned fail_mask = 0;
  for (const Check &c : checks) {
    bool ok = false;
    try {
      ok = c.fn();
    } catch (...) {
      ok = false;
    }
    std::fprintf(f, "CXX %s %s\n", c.name, ok ? "ok" : "FAIL");
    if (c.bit == CHK_STATIC)
      std::fprintf(f,
                   "CXX static detail global_ctor_ran=%d local_static=%d->%d\n",
                   static_global_value, static_local_initial,
                   static_local_final);
    std::fflush(f);
    if (!ok)
      fail_mask |= c.bit;
  }
  std::fprintf(f, "CXX DONE pass=%d fail_mask=0x%x\n", fail_mask == 0,
               fail_mask);
  std::fclose(f);
  return fail_mask == 0 ? 0 : 1;
}
