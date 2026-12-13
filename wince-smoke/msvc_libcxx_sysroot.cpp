//===-- msvc_libcxx_sysroot.cpp - libc++ MS ABI via sysroot -*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Stages S0-S3 of design/msvc-libcxx-sysroot.md.  Linked by
// the CI sysroot step with driver defaults only:
//   clang++ --target=armv5te-unknown-wince-msvc
//           --sysroot=<wince-msvc sysroot>
// so the root-separated Microsoft-ABI sysroot (libc++.a built
// with LIBCXX_ABI_FORCE_MICROSOFT + LIBCXX_NO_VCRUNTIME, plus
// libwince-msvc-rt.a as the ABI runtime instead of libc++abi)
// must close the link.  Exercises libc++ containers/streams,
// exceptions through libc++ frames, exception_ptr /
// make_exception_ptr / nested_exception, RTTI
// (typeid/dynamic_cast) and the std::exception hierarchy
// shared between libc++ headers and the runtime archive.
// Prints "msvc-libcxx-sysroot: pass=1" and returns 0 on
// success when run on device/QEMU (QEMU measurement is
// deferred; CI links and inspects the PE).
//
//===----------------------------------------------------------------------===//

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <exception>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <typeinfo>
#include <vector>

namespace {

struct Base {
  virtual ~Base() = default;
  virtual int value() const { return 1; }
};
struct Derived : Base {
  int value() const override { return 2; }
};

struct CustomError : std::exception {
  const char *what() const noexcept override { return "custom"; }
};

int check_containers() {
  std::string s = "wince";
  s += "-msvc";
  if (s != "wince-msvc" || s.find("msvc") != 6)
    return 1;
  std::vector<int> v = {5, 3, 8, 1};
  std::sort(v.begin(), v.end());
  if (std::accumulate(v.begin(), v.end(), 0) != 17 || v.front() != 1)
    return 2;
  std::map<std::string, int> m;
  m["a"] = 1;
  m["b"] = 2;
  if (m.size() != 2 || m["b"] != 2)
    return 3;
  auto p = std::make_unique<Derived>();
  std::optional<int> o = p->value();
  if (!o || *o != 2)
    return 4;
  std::ostringstream oss;
  oss << s << ':' << v.size();
  if (oss.str() != "wince-msvc:4")
    return 5;
  return 0;
}

int check_exceptions() {
  // std::runtime_error through libc++ frames, caught by base.
  try {
    throw std::runtime_error("boom");
  } catch (const std::exception &e) {
    if (std::strcmp(e.what(), "boom") != 0)
      return 10;
  }
  // current_exception / rethrow_exception round-trip.
  std::exception_ptr ep;
  try {
    throw CustomError();
  } catch (...) {
    ep = std::current_exception();
  }
  if (!ep)
    return 11;
  try {
    std::rethrow_exception(ep);
  } catch (const CustomError &e) {
    if (std::strcmp(e.what(), "custom") != 0)
      return 12;
  }
  // make_exception_ptr (the __GetExceptionInfo path).
  std::exception_ptr made = std::make_exception_ptr(std::bad_alloc());
  try {
    std::rethrow_exception(made);
  } catch (const std::bad_alloc &e) {
    if (!e.what() || !e.what()[0])
      return 13;
  }
  // nested_exception capture and rethrow.
  try {
    try {
      throw std::runtime_error("inner");
    } catch (...) {
      std::throw_with_nested(std::runtime_error("outer"));
    }
  } catch (const std::exception &e) {
    if (std::strcmp(e.what(), "outer") != 0)
      return 14;
    try {
      std::rethrow_if_nested(e);
      return 15;
    } catch (const std::runtime_error &inner) {
      if (std::strcmp(inner.what(), "inner") != 0)
        return 16;
    }
  }
  if (std::uncaught_exceptions() != 0)
    return 17;
  return 0;
}

int check_rtti() {
  Derived d;
  Base &b = d;
  if (typeid(b) != typeid(Derived))
    return 20;
  // MSVC-style name(): kind prefix plus scopes, with the
  // anonymous namespace spelled out.
  if (std::strcmp(typeid(Derived).name(),
                  "struct `anonymous namespace'::Derived") != 0)
    return 21;
  Derived *dp = dynamic_cast<Derived *>(&b);
  if (!dp || dp->value() != 2)
    return 22;
  Base plain;
  if (dynamic_cast<Derived *>(&plain) != nullptr)
    return 23;
  try {
    (void)dynamic_cast<Derived &>(plain);
    return 24;
  } catch (const std::bad_cast &) {
  }
  return 0;
}

} // namespace

int main() {
  int rc = check_containers();
  if (!rc)
    rc = check_exceptions();
  if (!rc)
    rc = check_rtti();
  std::printf("msvc-libcxx-sysroot: pass=%d rc=%d\n", rc == 0, rc);
  return rc;
}
