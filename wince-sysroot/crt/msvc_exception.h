//===-- msvc_exception.h - std::exception for the WinCE MSVC ABI -*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Minimal declaration of std::exception, std::bad_alloc,
// std::bad_cast, std::bad_typeid and the terminate/unexpected/
// new-handler registries for the Microsoft C++ ABI flavour of
// WinCE (--target=armv5te-unknown-wince-msvc), for code that
// uses exceptions without a C++ standard library header.  The
// implementation is self-contained in libwince-msvc-rt.a
// (msvc_exception.cpp, msvc_terminate.cpp, msvc_new_delete.cpp;
// stage E3 of design/msvc-eh-rtti.md) and is not imported from
// the device.  Catch matching is by TypeDescriptor decorated
// name, so these types match across images built with this
// toolchain even though each image carries its own runtime
// copy; exceptions still cannot cross into device-side code.
//
// The std::exception layout follows the Microsoft shape
// (vftable pointer, message pointer, ownership flag) so the
// what() message handling matches MSVC semantics: a message
// passed to the const char * constructor is copied, the
// default messages of bad_alloc/bad_cast/bad_typeid are static
// strings, and what() never returns null.
//
// Do not include this together with libc++ <exception>: that
// header declares the Itanium-ABI std::exception for the
// default WinCE triple.  A Microsoft-ABI libc++ sysroot is a
// separate stage (design/msvc-eh-rtti.md section 3.2); until
// then this header is the exception declaration for the msvc
// flavour.
//
//===----------------------------------------------------------------------===//

#ifndef WINCE_MSVC_EXCEPTION_H
#define WINCE_MSVC_EXCEPTION_H

namespace std {

class exception {
public:
  exception() noexcept;
  // Microsoft extension, as in MSVC: copies the message.
  exception(const char *message) noexcept;
  exception(const exception &other) noexcept;
  exception &operator=(const exception &other) noexcept;
  virtual ~exception() noexcept;
  virtual const char *what() const noexcept;

protected:
  // Internal: stores the message pointer without copying it.
  // Used for the static default messages of the derived types,
  // so throwing bad_alloc does not itself allocate.
  exception(const char *message, int) noexcept;

private:
  const char *_What;
  bool _DoFree;
};

// The derived types declare their own destructor and what()
// override, matching the libc++ Microsoft-ABI headers
// (<new>/<typeinfo>/<exception> in the wince-msvc sysroot), so
// a TU including either this header or the libc++ one sees the
// same layout and vftable shape.  The definitions live in
// msvc_exception.cpp, which is therefore also where each
// vftable (??_7bad_alloc@std@@6B@ and friends) is emitted;
// libc++ is built to not define these types for this flavour
// (design/msvc-libcxx-sysroot.md section 2.2 ownership split).
class bad_alloc : public exception {
public:
  bad_alloc() noexcept;
  bad_alloc(const char *message) noexcept;
  ~bad_alloc() noexcept override;
  const char *what() const noexcept override;

protected:
  // Static-message form, as in exception above.
  bad_alloc(const char *message, int) noexcept;
};

class bad_array_new_length : public bad_alloc {
public:
  bad_array_new_length() noexcept;
  bad_array_new_length(const char *message) noexcept;
  ~bad_array_new_length() noexcept override;
  const char *what() const noexcept override;
};

class bad_exception : public exception {
public:
  bad_exception() noexcept;
  bad_exception(const char *message) noexcept;
  ~bad_exception() noexcept override;
  const char *what() const noexcept override;
};

class bad_cast : public exception {
public:
  bad_cast() noexcept;
  bad_cast(const char *message) noexcept;
  ~bad_cast() noexcept override;
  const char *what() const noexcept override;
};

class bad_typeid : public exception {
public:
  bad_typeid() noexcept;
  bad_typeid(const char *message) noexcept;
  ~bad_typeid() noexcept override;
  const char *what() const noexcept override;
};

struct nothrow_t {
  explicit nothrow_t(int) {}
};
extern const nothrow_t nothrow;

enum class align_val_t : __SIZE_TYPE__ {};

int uncaught_exceptions() noexcept;
bool uncaught_exception() noexcept;

typedef void (*terminate_handler)();
typedef void (*unexpected_handler)();
typedef void (*new_handler)();

// Handler registries are process-wide (per image, with the
// statically linked runtime).  Installing a null terminate or
// unexpected handler restores the default (abort for
// terminate, terminate for unexpected); get_terminate and
// get_unexpected then return a null pointer.  A terminate
// handler that returns, or that calls terminate again, ends in
// abort; an unexpected handler that returns calls terminate.
[[noreturn]] void terminate() noexcept;
terminate_handler set_terminate(terminate_handler handler) noexcept;
terminate_handler get_terminate() noexcept;

[[noreturn]] void unexpected();
unexpected_handler set_unexpected(unexpected_handler handler) noexcept;
unexpected_handler get_unexpected() noexcept;

new_handler set_new_handler(new_handler handler) noexcept;
new_handler get_new_handler() noexcept;

} // namespace std

// operator new/delete declarations (the <new> surface this
// flavour has).  The driver defaults sized/aligned
// deallocation off for user code, matching the CE-generation
// runtime surface, but the sized and aligned forms are
// provided as well: libc++ itself is built with them, and a
// program may enable them explicitly.  Definitions are in
// msvc_new_delete.cpp; a program may define its own instead,
// in which case that archive member is not pulled.
void *operator new(__SIZE_TYPE__ size);
void *operator new[](__SIZE_TYPE__ size);
void *operator new(__SIZE_TYPE__ size, const std::nothrow_t &) noexcept;
void *operator new[](__SIZE_TYPE__ size, const std::nothrow_t &) noexcept;
void *operator new(__SIZE_TYPE__ size, std::align_val_t alignment);
void *operator new[](__SIZE_TYPE__ size, std::align_val_t alignment);
void *operator new(__SIZE_TYPE__ size, std::align_val_t alignment,
                   const std::nothrow_t &) noexcept;
void *operator new[](__SIZE_TYPE__ size, std::align_val_t alignment,
                     const std::nothrow_t &) noexcept;
void operator delete(void *ptr) noexcept;
void operator delete[](void *ptr) noexcept;
void operator delete(void *ptr, __SIZE_TYPE__ size) noexcept;
void operator delete[](void *ptr, __SIZE_TYPE__ size) noexcept;
void operator delete(void *ptr, std::align_val_t alignment) noexcept;
void operator delete[](void *ptr, std::align_val_t alignment) noexcept;
void operator delete(void *ptr, __SIZE_TYPE__ size,
                     std::align_val_t alignment) noexcept;
void operator delete[](void *ptr, __SIZE_TYPE__ size,
                       std::align_val_t alignment) noexcept;
void operator delete(void *ptr, const std::nothrow_t &) noexcept;
void operator delete[](void *ptr, const std::nothrow_t &) noexcept;

#endif // WINCE_MSVC_EXCEPTION_H
