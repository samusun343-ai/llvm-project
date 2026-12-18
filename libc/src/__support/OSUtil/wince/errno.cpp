//===-- WinCE error translation ---------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Ported from libc-min/src/errno.c (the errno cell itself is LLVM
// libc's thread_local errno; only the translation table moves).
//
//===----------------------------------------------------------------------===//

#include "src/__support/OSUtil/wince/errno.h"

#include "src/__support/OSUtil/wince/contracts.h"

#include "hdr/errno_macros.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {
namespace wince {

int errno_from_win32_known(DWORD code) {
  switch (code) {
  case ERROR_SUCCESS:
    return 0;
  case ERROR_FILE_NOT_FOUND:
  case ERROR_PATH_NOT_FOUND:
  case ERROR_NO_MORE_FILES:
  case ERROR_BAD_PATHNAME:
    return ENOENT;
  case ERROR_ACCESS_DENIED:
    return EACCES;
  case ERROR_WRITE_PROTECT:
    return EROFS;
  case ERROR_SHARING_VIOLATION:
  case ERROR_LOCK_VIOLATION:
    return EBUSY;
  case ERROR_DIRECTORY:
    return ENOTDIR;
  case ERROR_FILENAME_EXCED_RANGE:
    return ENAMETOOLONG;
  case ERROR_INVALID_HANDLE:
    return EBADF;
  case ERROR_NOT_ENOUGH_MEMORY:
  case ERROR_OUT_OF_MEMORY:
    return ENOMEM;
  case ERROR_INVALID_PARAMETER:
  case ERROR_INVALID_NAME:
    return EINVAL;
  case ERROR_ALREADY_EXISTS:
  case ERROR_FILE_EXISTS:
    return EEXIST;
  case ERROR_HANDLE_EOF:
    return EIO;
  case ERROR_BROKEN_PIPE:
    return EPIPE;
  case ERROR_DISK_FULL:
    return ENOSPC;
  case ERROR_NOT_SUPPORTED:
    return ENOTSUP;
  case ERROR_DIR_NOT_EMPTY:
    return ENOTEMPTY;
  default:
    return 0; // no honest mapping; errno_from_win32 substitutes EIO
  }
}

int errno_from_win32(DWORD code) {
  // ERROR_SUCCESS maps to 0, which is also errno_from_win32_known's
  // "no honest mapping" sentinel: keep success out of the EIO
  // substitution (a healthy SO_ERROR / GetLastError()==0 must stay 0,
  // not become EIO).
  if (code == ERROR_SUCCESS)
    return 0;
  int rc = errno_from_win32_known(code);
  return rc != 0 ? rc : EIO;
}

int last_errno() { return errno_from_win32(::GetLastError()); }

// Winsock table, moved from socket.cpp (merged contract layer:
// one table for socket failures and __wince_native_error_to_errno).
int errno_from_wsa_known(int wsa) {
  switch (wsa) {
  case 0:
    return 0;
  case 10004: /* WSAEINTR */
    return EINTR;
  case 10009: /* WSAEBADF */
    return EBADF;
  case 10013: /* WSAEACCES */
    return EACCES;
  case 10014: /* WSAEFAULT */
    return EFAULT;
  case 10022: /* WSAEINVAL */
    return EINVAL;
  case 10024: /* WSAEMFILE */
    return EMFILE;
  case 10035: /* WSAEWOULDBLOCK */
    return EAGAIN;
  case 10036: /* WSAEINPROGRESS */
    return EINPROGRESS;
  case 10037: /* WSAEALREADY */
    return EALREADY;
  case 10038: /* WSAENOTSOCK */
    return ENOTSOCK;
  case 10039: /* WSAEDESTADDRREQ */
    return EDESTADDRREQ;
  case 10040: /* WSAEMSGSIZE */
    return EMSGSIZE;
  case 10041: /* WSAEPROTOTYPE */
    return EPROTOTYPE;
  case 10042: /* WSAENOPROTOOPT */
    return ENOPROTOOPT;
  case 10043: /* WSAEPROTONOSUPPORT */
  case 10044: /* WSAESOCKTNOSUPPORT */
    return EPROTONOSUPPORT;
  case 10045: /* WSAEOPNOTSUPP */
    return EOPNOTSUPP;
  case 10047: /* WSAEAFNOSUPPORT */
  case 10046: /* WSAEPFNOSUPPORT */
    return EAFNOSUPPORT;
  case 10048: /* WSAEADDRINUSE */
    return EADDRINUSE;
  case 10049: /* WSAEADDRNOTAVAIL */
    return EADDRNOTAVAIL;
  case 10050: /* WSAENETDOWN */
    return ENETDOWN;
  case 10051: /* WSAENETUNREACH */
    return ENETUNREACH;
  case 10052: /* WSAENETRESET */
    return ENETRESET;
  case 10053: /* WSAECONNABORTED */
    return ECONNABORTED;
  case 10054: /* WSAECONNRESET */
    return ECONNRESET;
  case 10055: /* WSAENOBUFS */
    return ENOBUFS;
  case 10056: /* WSAEISCONN */
    return EISCONN;
  case 10057: /* WSAENOTCONN */
    return ENOTCONN;
  case 10058: /* WSAESHUTDOWN */
    return ESHUTDOWN;
  case 10060: /* WSAETIMEDOUT */
    return ETIMEDOUT;
  case 10061: /* WSAECONNREFUSED */
    return ECONNREFUSED;
  case 10064: /* WSAEHOSTDOWN */
    return EHOSTDOWN;
  case 10065: /* WSAEHOSTUNREACH */
    return EHOSTUNREACH;
  case 10091: /* WSASYSNOTREADY */
  case 10092: /* WSAVERNOTSUPPORTED */
  case 10093: /* WSANOTINITIALISED */
    return EIO;
  case 11001: /* WSAHOST_NOT_FOUND */
  case 11004: /* WSANO_DATA */
    return ENXIO;
  case 11002: /* WSATRY_AGAIN */
    return EAGAIN;
  default:
    return 0; // no honest mapping; errno_from_wsa substitutes EIO
  }
}

int errno_from_wsa(int wsa) {
  // Same sentinel collision as errno_from_win32: WSA 0 (no pending
  // socket error, e.g. getsockopt SO_ERROR on a healthy socket)
  // maps to 0 and must not be substituted with EIO.
  if (wsa == 0)
    return 0;
  int rc = errno_from_wsa_known(wsa);
  return rc != 0 ? rc : EIO;
}


} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

// os::wince base contract: the translation itself, exported so
// std can translate a native GetLastError value it obtained
// through a raw handle call without reimplementing the table
// (and drifting from it).  Pure: does not read or set errno /
// GetLastError.
extern "C" int __wince_errno_from_win32(uint32_t code) {
  return LIBC_NAMESPACE::wince::errno_from_win32(code);
}

// Same, for the current GetLastError() value.
extern "C" int __wince_errno_from_last_error(void) {
  return LIBC_NAMESPACE::wince::last_errno();
}

// WSA error -> errno translation, exported for the same reason as
// __wince_errno_from_win32: one table, no drift.  Pure.
extern "C" int __wince_errno_from_wsa(int wsa) {
  return LIBC_NAMESPACE::wince::errno_from_wsa(wsa);
}

// The single native-code -> errno mapping std uses
// (error_from_last_error / error_from_wsa_last_error): covers
// GetLastError codes and Winsock codes (which live at 10000+).
// Returns 0 when there is no honest mapping, so std can report
// the native code as Uncategorized instead of a fabricated errno.
// Pure: reads/writes neither errno nor GetLastError.
extern "C" int __wince_native_error_to_errno(uint32_t code) {
  using namespace LIBC_NAMESPACE::wince;
  if (code >= 10000) {
    int rc = errno_from_wsa_known(static_cast<int>(code));
    if (rc != 0)
      return rc;
  }
  return errno_from_win32_known(code);
}
