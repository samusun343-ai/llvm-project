//===-- msvc_type_info.cpp - type_info and __RTtypeid -------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Self-contained type_info implementation for the Microsoft C++
// ABI flavour of WinCE (--target=armv5te-unknown-wince-msvc),
// stage R1 of design/msvc-eh-rtti.md.  Defining the virtual
// destructor here emits ??_7type_info@@6B@, the vftable every
// compiler-generated TypeDescriptor (??_R0) points at; nothing is
// imported from the device.  Comparison, ordering and hashing
// are all based on the decorated name, so they agree across
// modules (and with device-side TypeDescriptors) even when the
// descriptor objects themselves are distinct.
//
// name() undecorates only the frequent shapes (class/struct/
// union with plain nested names, fundamental types, one level of
// pointer) and returns the decorated name for anything else
// (templates, back-references, member pointers, ...).  That is a
// documented deviation from MSVC name(), which undecorates
// everything; uniqueness and stability of the returned string
// are preserved either way.  Undecorated strings are bump-
// allocated from a fixed arena and cached in the descriptor's
// spare field; when the arena fills up, name() falls back to
// the decorated name instead of allocating.
//
// __RTtypeid on a null pointer throws std::bad_typeid (stage
// E3, __wince_msvc_throw_bad_typeid in msvc_exception.cpp),
// never a silent null return.
//
//===----------------------------------------------------------------------===//

#include "msvc_rtti_internal.h"
#include "msvc_type_info.h"

namespace {

using wince_msvc_rtti::CompleteObjectLocator;
using wince_msvc_rtti::TypeDescriptor;
using wince_msvc_rtti::complete_object;
using wince_msvc_rtti::locator_of;

int decorated_compare(const char *a, const char *b) {
  while (*a && *a == *b) {
    ++a;
    ++b;
  }
  return static_cast<unsigned char>(*a) - static_cast<unsigned char>(*b);
}

// ---- undecoration -------------------------------------------------------

char name_arena[4096];
unsigned name_arena_used;

char *arena_alloc(unsigned size) {
  if (size > sizeof(name_arena) - name_arena_used)
    return nullptr;
  char *p = name_arena + name_arena_used;
  name_arena_used += size;
  return p;
}

struct Fundamental {
  const char *decorated;
  const char *name;
};

const Fundamental fundamentals[] = {
    {".X", "void"},           {".D", "char"},
    {".C", "signed char"},    {".E", "unsigned char"},
    {".F", "short"},          {".G", "unsigned short"},
    {".H", "int"},            {".I", "unsigned int"},
    {".J", "long"},           {".K", "unsigned long"},
    {".M", "float"},          {".N", "double"},
    {".O", "long double"},    {"._N", "bool"},
    {"._W", "wchar_t"},       {"._J", "__int64"},
    {"._K", "unsigned __int64"},
};

// A plain identifier component: no template markers, no
// back-reference digits, no '$'/'?' encodings.
bool plain_component(const char *begin, const char *end) {
  if (begin == end)
    return false;
  for (const char *p = begin; p != end; ++p) {
    char c = *p;
    bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_';
    if (!ok)
      return false;
  }
  return !(*begin >= '0' && *begin <= '9');
}

// Undecorate ".?AVName@Scope@...@@" (kind is V/U/T for
// class/struct/union) into out[0..cap).  Returns the length, or
// -1 when the shape is not one we undecorate.
int undecorate_class(const char *decorated, char *out, unsigned cap) {
  const char *prefix;
  switch (decorated[3]) {
  case 'V':
    prefix = "class ";
    break;
  case 'U':
    prefix = "struct ";
    break;
  case 'T':
    prefix = "union ";
    break;
  default:
    return -1;
  }
  // Collect components: Name, Scope1, Scope2, ... terminated by
  // an empty component ("@@").  At most 16 nested scopes.
  const char *comp[17];
  unsigned comp_len[17];
  bool comp_anon[17];
  unsigned ncomp = 0;
  const char *p = decorated + 4;
  for (;;) {
    const char *at = p;
    while (*at && *at != '@')
      ++at;
    if (*at != '@' || ncomp == 17)
      return -1;
    if (at == p)
      break; // empty component: end of the nested name
    // An anonymous-namespace scope is encoded "?A0x<hex hash>"
    // and undecorates to "`anonymous namespace'", as in MSVC.
    bool anon = at - p > 4 && p[0] == '?' && p[1] == 'A' && p[2] == '0' &&
                p[3] == 'x';
    if (anon) {
      for (const char *q = p + 4; q != at; ++q) {
        bool hex = (*q >= '0' && *q <= '9') || (*q >= 'a' && *q <= 'f') ||
                   (*q >= 'A' && *q <= 'F');
        if (!hex)
          anon = false;
      }
    }
    if (!anon && !plain_component(p, at))
      return -1;
    comp[ncomp] = p;
    comp_len[ncomp] = static_cast<unsigned>(at - p);
    comp_anon[ncomp] = anon;
    ++ncomp;
    p = at + 1;
  }
  if (ncomp == 0 || p[1] != '\0')
    return -1;

  unsigned len = 0;
  auto append = [&](const char *s, unsigned n) {
    if (len + n >= cap)
      return false;
    for (unsigned i = 0; i != n; ++i)
      out[len++] = s[i];
    return true;
  };
  unsigned prefix_len = 0;
  while (prefix[prefix_len])
    ++prefix_len;
  if (!append(prefix, prefix_len))
    return -1;
  // Scopes outermost-first, then the name itself.
  for (unsigned i = ncomp - 1; i != 0; --i) {
    const char *scope = comp_anon[i] ? "`anonymous namespace'" : comp[i];
    unsigned scope_len = comp_anon[i] ? 21 : comp_len[i];
    if (!append(scope, scope_len) || !append("::", 2))
      return -1;
  }
  if (!append(comp[0], comp_len[0]))
    return -1;
  out[len] = '\0';
  return static_cast<int>(len);
}

const char *undecorate(const char *decorated) {
  for (const Fundamental &f : fundamentals)
    if (decorated_compare(decorated, f.decorated) == 0)
      return f.name;

  char buf[512];
  int len = -1;
  bool pointer = false;
  bool const_pointee = false;
  if (decorated[0] == '.' && decorated[1] == '?' && decorated[2] == 'A') {
    len = undecorate_class(decorated, buf, sizeof(buf) - 3);
  } else if (decorated[0] == '.' && decorated[1] == 'P' &&
             (decorated[2] == 'A' || decorated[2] == 'B')) {
    // ".PAUFoo@@" / ".PBUFoo@@" / ".PAH": pointer (to const)
    // pointee, where the pointee encoding follows ".PA"/".PB"
    // directly.  Rebuild a ".?AU..." view for the class
    // undecorator, or match a fundamental pointee (".H" etc.).
    pointer = true;
    const_pointee = decorated[2] == 'B';
    char view[512];
    unsigned i = 0;
    view[i++] = '.';
    const char *rest = decorated + 3;
    while (*rest && i + 1 < sizeof(view))
      view[i++] = *rest++;
    if (*rest)
      return nullptr;
    view[i] = '\0';
    for (const Fundamental &f : fundamentals) {
      if (decorated_compare(view, f.decorated) == 0) {
        unsigned n = 0;
        while (f.name[n] && n + 1 < sizeof(buf)) {
          buf[n] = f.name[n];
          ++n;
        }
        buf[n] = '\0';
        len = static_cast<int>(n);
        break;
      }
    }
    if (len < 0) {
      // ".UFoo@@" -> ".?AUFoo@@": insert "?A" after the dot.
      char class_view[512];
      unsigned j = 0;
      class_view[j++] = '.';
      class_view[j++] = '?';
      class_view[j++] = 'A';
      unsigned k = 1;
      while (view[k] && j + 1 < sizeof(class_view))
        class_view[j++] = view[k++];
      if (view[k])
        return nullptr;
      class_view[j] = '\0';
      len = undecorate_class(class_view, buf, sizeof(buf) - 9);
    }
  }
  if (len < 0)
    return nullptr;

  unsigned total = static_cast<unsigned>(len) + 1;
  if (pointer)
    total += 2; // " *"
  if (const_pointee)
    total += 6; // "const " is folded into the class prefix below
  char *result = arena_alloc(total);
  if (!result)
    return nullptr;
  unsigned pos = 0;
  if (const_pointee) {
    // "class Foo" -> "const class Foo *", matching MSVC order.
    const char *c = "const ";
    while (*c)
      result[pos++] = *c++;
  }
  for (int i = 0; i != len; ++i)
    result[pos++] = buf[i];
  if (pointer) {
    result[pos++] = ' ';
    result[pos++] = '*';
  }
  result[pos] = '\0';
  return result;
}

} // namespace

// The constructor is never called for compiler-generated
// TypeDescriptors; defining it (and the destructor) in this TU
// is what makes the compiler emit ??_7type_info@@6B@ here.
type_info::type_info() : __spare(nullptr) { __decorated[0] = '\0'; }

type_info::~type_info() {}

// Clang names the external type_info vftable reference it puts in
// every TypeDescriptor ??_7type_info@@6B@, so in this TU, where
// the vftable itself is also defined, the TypeDescriptor for
// type_info ends up referencing a renamed external
// ??_7type_info@@6B@.1 that nothing defines.  Alias it to the
// real vftable so the link closes and typeid on a type_info
// object finds its CompleteObjectLocator.
__asm__(".globl \"??_7type_info@@6B@.1\"\n"
        ".set \"??_7type_info@@6B@.1\", \"??_7type_info@@6B@\"\n");

const char *type_info::raw_name() const { return __decorated; }

const char *type_info::name() const {
  if (__spare)
    return static_cast<const char *>(__spare);
  const char *undecorated = undecorate(__decorated);
  if (!undecorated)
    return __decorated;
  // The descriptor object is a non-const global even though
  // name() is const; the spare field exists for this cache.
  const_cast<type_info *>(this)->__spare =
      const_cast<char *>(undecorated);
  return undecorated;
}

int type_info::__compare(const type_info &rhs) const {
  if (this == &rhs)
    return 0;
  return decorated_compare(__decorated, rhs.__decorated);
}

bool type_info::before(const type_info &rhs) const {
  return __compare(rhs) < 0;
}

bool type_info::operator==(const type_info &rhs) const {
  return __compare(rhs) == 0;
}

bool type_info::operator!=(const type_info &rhs) const {
  return __compare(rhs) != 0;
}

__SIZE_TYPE__ type_info::hash_code() const {
  // FNV-1a over the decorated name: stable across modules.
  unsigned hash = 2166136261u;
  for (const char *p = __decorated; *p; ++p) {
    hash ^= static_cast<unsigned char>(*p);
    hash *= 16777619u;
  }
  return hash;
}

extern "C" void *__RTtypeid(void *object) {
  if (!object)
    __wince_msvc_throw_bad_typeid();
  const CompleteObjectLocator *locator = locator_of(object);
  return const_cast<TypeDescriptor *>(locator->typeDescriptor);
}

extern "C" void *__RTCastToVoid(void *object) {
  if (!object)
    return nullptr;
  const CompleteObjectLocator *locator = locator_of(object);
  return const_cast<char *>(complete_object(object, locator));
}
