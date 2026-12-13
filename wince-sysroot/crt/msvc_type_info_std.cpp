//===-- msvc_type_info_std.cpp - std::type_info (WinCE MSVC) --*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// libc++'s Microsoft-ABI <typeinfo> (built without the
// VCRuntime for this flavour) declares type_info inside
// namespace std, while the compiler-generated TypeDescriptors
// and wince/msvc_type_info.h use the global ::type_info MSVC
// itself uses.  The layout is identical, so this TU provides
// the std:: spelling as forwarding definitions over the
// ::type_info implementation in msvc_type_info.cpp; a TU
// including either header links against this one runtime, and
// typeid results (TypeDescriptors whose vftable is
// ??_7type_info@@6B@) work through either spelling.  This is
// a separate TU because msvc_type_info.h aliases
// std::type_info to ::type_info, which cannot coexist with
// the distinct std:: class definition below in one TU.
//
//===----------------------------------------------------------------------===//

// The global type_info surface this forwards to (declared in
// wince/msvc_type_info.h; repeated here without its
// std:: alias, see the file header).
class type_info {
public:
  virtual ~type_info();
  const char *name() const;
  bool before(const type_info &rhs) const;
  __SIZE_TYPE__ hash_code() const;
  bool operator==(const type_info &rhs) const;
  bool operator!=(const type_info &rhs) const;

private:
  [[maybe_unused]] void *__spare; // layout only, see msvc_type_info.cpp
  [[maybe_unused]] char __decorated[1];
};

namespace std {

class type_info {
public:
  virtual ~type_info();
  const char *name() const noexcept;
  bool before(const type_info &rhs) const noexcept;
  __SIZE_TYPE__ hash_code() const noexcept;
  bool operator==(const type_info &rhs) const noexcept;
  bool operator!=(const type_info &rhs) const noexcept;

private:
  int __compare(const type_info &rhs) const noexcept;
  [[maybe_unused]] void *__spare; // layout only, see msvc_type_info.cpp
  [[maybe_unused]] char __decorated[1];
};

namespace {
const ::type_info &as_global(const type_info &ti) {
  return reinterpret_cast<const ::type_info &>(ti);
}
} // namespace

type_info::~type_info() {}

const char *type_info::name() const noexcept {
  return as_global(*this).name();
}

int type_info::__compare(const type_info &rhs) const noexcept {
  if (as_global(*this) == as_global(rhs))
    return 0;
  return as_global(*this).before(as_global(rhs)) ? -1 : 1;
}

bool type_info::before(const type_info &rhs) const noexcept {
  return __compare(rhs) < 0;
}

__SIZE_TYPE__ type_info::hash_code() const noexcept {
  return as_global(*this).hash_code();
}

bool type_info::operator==(const type_info &rhs) const noexcept {
  return __compare(rhs) == 0;
}

bool type_info::operator!=(const type_info &rhs) const noexcept {
  return __compare(rhs) != 0;
}

} // namespace std
