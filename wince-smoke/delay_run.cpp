//===-- delay_run.cpp - delay-load self-check ---------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// Delay-load (design/compiler-gaps.md chapter 1, design/delayload.md):
// ws2.dll is linked with -Wl,--delayload=ws2.dll, so none of its
// functions are in the normal import table; the first call to each
// goes through the ARM delay thunk + tail-merge into the crt helper
// (__delayLoadHelper2, wince-sysroot/crt/delayimp.c), which
// LoadLibraryW's ws2.dll and patches that function's IAT slot.
//
// The big unknown this sample exists to settle is what the CE
// loader does with the delay import directory.  Markers are written
// (and flushed) before the first ws2 call, so the result file
// distinguishes the cases even if the first call crashes or wedges:
//
//   * No result file at all: the loader rejected the image or tried
//     to bind the delay directory eagerly and failed (or crt0
//     itself broke; the other samples separate that).
//   * BEGIN + pe markers, ws2 already loaded / module slot filled /
//     IAT slots pointing outside this image before any call: the
//     loader processed the delay directory itself (eager load or
//     pre-binding).  Delay-load would still work, just not lazily.
//   * BEGIN + pe markers, ws2 not loaded, IAT slots even and
//     pointing at ARM thunks in this image, then stage markers
//     advancing: the loader ignores the directory and the helper
//     does the work -- the design assumption.
//   * Stuck at "before-first-call": the thunk/tail-merge/helper
//     path itself is broken (wrong mode, bad descriptor, ...).
//
// Checks (fail_mask bits):
//   0x01 delay directory present with a ws2.dll descriptor, and
//        ws2.dll absent from the normal import directory
//   0x02 before any ws2 call: ws2 not loaded, module slot NULL,
//        every delay IAT slot even, inside this image, and pointing
//        at an ARM thunk (ldr ip,[pc,#0] / b / .word &slot)
//   0x04 first call (raw WSAStartup) succeeds
//   0x08 after it: module slot filled, ws2 loaded, WSAStartup slot
//        patched away from its thunk, and a not-yet-called slot
//        (gethostname) still pointing at its thunk -- per-function
//        laziness, not whole-DLL binding
//   0x10 second calls: WSAStartup again, gethostname (slot patches;
//        its return code is informational, QEMU hostname state is
//        unknown), raw socket/closesocket, and a 5-argument
//        setsockopt as that function's first call (stack argument
//        must survive the thunk's push)
//   0x20 libc BSD socket()/close() over the same delay IAT
//   0x40 failure hook never called
//
// Verdict in \Storage Card\RESULT-DELAY.TXT, last line authoritative:
//   DELAY DONE pass=<0|1> fail_mask=0x<hex>
//
// Built a second time with -DDELAY_FAIL_MODE (delay-fail-run.exe):
// imports one ordinal from wince_no_such.dll, delay-loaded.  The
// failure hook writes the verdict and the helper then abort()s, so
// a DELAY-FAIL DONE pass=1 line followed by process death is the
// expected outcome; no result file there means the loader tried to
// bind the delay directory at startup and died before main.
//
//===----------------------------------------------------------------------===//

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <sys/socket.h>
#include <unistd.h>

#include "wince_api.h" /* raw __wince_ws2_* + coredll declarations */

extern "C" char __ImageBase;

#ifndef DELAY_FAIL_MODE
static const char result_path[] = "\\Storage Card\\RESULT-DELAY.TXT";
#else
static const char result_path[] = "\\Storage Card\\RESULT-DELAY-FAIL.TXT";
extern "C" __declspec(dllimport) int __wince_no_such_fn();
#endif

static FILE *out;
#ifndef DELAY_FAIL_MODE
static unsigned fail_mask;
#endif
static int hook_calls;

extern "C" void __wince_delay_load_failure(const char *dll_name,
                                           const char *func_name,
                                           unsigned ordinal,
                                           unsigned long error) {
  ++hook_calls;
  if (out) {
    std::fprintf(out,
                 "DELAY hook dll=%s func=%s ordinal=%u error=%lu\n",
                 dll_name ? dll_name : "(null)",
                 func_name ? func_name : "(ordinal)", ordinal, error);
#ifdef DELAY_FAIL_MODE
    /* The helper abort()s after this returns; the verdict must
     * already be on disk. */
    std::fprintf(out, "DELAY-FAIL DONE pass=1 fail_mask=0x0\n");
#endif
    std::fflush(out);
  }
}

static void stage(const char *name) {
  std::fprintf(out, "DELAY stage %s\n", name);
  std::fflush(out);
}

#ifndef DELAY_FAIL_MODE
static void check(unsigned bit, const char *name, bool ok) {
  std::fprintf(out, "DELAY %s %s\n", name, ok ? "ok" : "FAIL");
  std::fflush(out);
  if (!ok)
    fail_mask |= bit;
}
#endif

#ifndef DELAY_FAIL_MODE
namespace {

const uint8_t *image_base() {
  return reinterpret_cast<const uint8_t *>(&__ImageBase);
}

uint32_t rd32(const uint8_t *p) {
  uint32_t v;
  std::memcpy(&v, p, sizeof(v));
  return v;
}

bool name_is(const char *a, const char *b) {
  for (;; ++a, ++b) {
    char ca = *a, cb = *b;
    if (ca >= 'A' && ca <= 'Z')
      ca = char(ca - 'A' + 'a');
    if (cb >= 'A' && cb <= 'Z')
      cb = char(cb - 'A' + 'a');
    if (ca != cb)
      return false;
    if (ca == '\0')
      return true;
  }
}

struct DelayInfo {
  bool present = false;       /* delay directory + ws2 descriptor */
  bool in_normal_imports = false;
  uint32_t attributes = 0;
  uint32_t size_of_image = 0;
  HMODULE *module_slot = nullptr;
  void **iat = nullptr;
  const uint32_t *int_table = nullptr;
  int count = 0;              /* INT entries before the terminator */

  int index_of_ordinal(unsigned ordinal) const {
    for (int i = 0; i < count; ++i)
      if (int_table[i] == (0x80000000u | ordinal))
        return i;
    return -1;
  }
};

/* Parse our own PE headers: data directory 13 is the delay import
 * descriptor table, directory 1 the normal import table. */
DelayInfo parse_pe() {
  DelayInfo info;
  const uint8_t *base = image_base();
  uint32_t pe_off = rd32(base + 0x3c);
  const uint8_t *opt = base + pe_off + 24; /* PE32 optional header */
  info.size_of_image = rd32(opt + 56);
  uint32_t import_rva = rd32(opt + 96 + 1 * 8);
  uint32_t delay_rva = rd32(opt + 96 + 13 * 8);
  std::fprintf(out,
               "DELAY pe base=%p size_of_image=0x%x import_rva=0x%x "
               "delay_rva=0x%x module_handle_null=%p\n",
               (const void *)base, info.size_of_image, import_rva,
               delay_rva, (void *)GetModuleHandleW(nullptr));
  std::fflush(out);

  if (import_rva) {
    for (const uint8_t *d = base + import_rva;; d += 20) {
      uint32_t lookup = rd32(d), name_rva = rd32(d + 12),
               addr = rd32(d + 16);
      if (!lookup && !name_rva && !addr)
        break;
      const char *name = reinterpret_cast<const char *>(base + name_rva);
      std::fprintf(out, "DELAY pe import %s\n", name);
      if (name_is(name, "ws2.dll"))
        info.in_normal_imports = true;
    }
    std::fflush(out);
  }

  if (!delay_rva)
    return info;
  for (const uint8_t *d = base + delay_rva;; d += 32) {
    uint32_t attrs = rd32(d), name_rva = rd32(d + 4);
    if (!attrs && !name_rva && !rd32(d + 8) && !rd32(d + 12))
      break;
    uintptr_t field_base = (attrs & 1) ? uintptr_t(base) : 0;
    const char *name =
        reinterpret_cast<const char *>(field_base + name_rva);
    std::fprintf(out,
                 "DELAY pe delay-desc name=%s attrs=0x%x "
                 "module_rva=0x%x iat_rva=0x%x int_rva=0x%x\n",
                 name, attrs, rd32(d + 8), rd32(d + 12), rd32(d + 16));
    if (!name_is(name, "ws2.dll"))
      continue;
    info.present = true;
    info.attributes = attrs;
    info.module_slot =
        reinterpret_cast<HMODULE *>(field_base + rd32(d + 8));
    info.iat = reinterpret_cast<void **>(field_base + rd32(d + 12));
    info.int_table =
        reinterpret_cast<const uint32_t *>(field_base + rd32(d + 16));
    while (info.int_table[info.count] != 0)
      ++info.count;
    std::fprintf(out, "DELAY pe delay count=%d module_slot=%p\n",
                 info.count, *info.module_slot);
  }
  std::fflush(out);
  return info;
}

/* Is this IAT slot still in its initial state: even, inside this
 * image, pointing at an ARM delay thunk whose literal is the slot
 * address itself? */
bool slot_is_thunk(const DelayInfo &info, int index) {
  uintptr_t base = uintptr_t(image_base());
  uintptr_t slot = uintptr_t(info.iat[index]);
  if (slot & 1)
    return false;
  if (slot < base || slot >= base + info.size_of_image)
    return false;
  const uint8_t *thunk = reinterpret_cast<const uint8_t *>(slot);
  bool shape = rd32(thunk) == 0xe59fc000u /* ldr ip, [pc, #0] */ &&
               (rd32(thunk + 4) & 0xff000000u) == 0xea000000u /* b */ &&
               rd32(thunk + 8) == uintptr_t(&info.iat[index]);
  std::fprintf(out,
               "DELAY slot[%d] value=%p thunk_shape=%d words=%08x "
               "%08x %08x\n",
               index, (void *)slot, shape ? 1 : 0, rd32(thunk),
               rd32(thunk + 4), rd32(thunk + 8));
  std::fflush(out);
  return shape;
}

} // namespace
#endif /* !DELAY_FAIL_MODE */

int main() {
  out = std::fopen(result_path, "w");
  if (!out)
    return 1;
#ifdef DELAY_FAIL_MODE
  std::fprintf(out, "DELAY-FAIL BEGIN\n");
  stage("before-first-call");
  /* Expected: never returns.  The hook writes the verdict, then
   * the helper abort()s. */
  int rc = __wince_no_such_fn();
  std::fprintf(out, "DELAY-FAIL call returned rc=%d hook_calls=%d\n", rc,
               hook_calls);
  std::fprintf(out, "DELAY-FAIL DONE pass=0 fail_mask=0x1\n");
  std::fclose(out);
  return 1;
#else
  std::fprintf(out, "DELAY BEGIN\n");
  std::fflush(out);

  DelayInfo info = parse_pe();
  check(0x01, "delay-dir", info.present && !info.in_normal_imports &&
                               info.count > 0);
  if (!info.present) {
    std::fprintf(out, "DELAY DONE pass=0 fail_mask=0x%x\n", fail_mask);
    std::fclose(out);
    return 1;
  }

  const int idx_startup = info.index_of_ordinal(38);  /* WSAStartup */
  const int idx_hostname = info.index_of_ordinal(55); /* gethostname */
  const int idx_socket = info.index_of_ordinal(82);   /* socket */
  const int idx_setsockopt = info.index_of_ordinal(80);
  std::fprintf(out,
               "DELAY pe indices startup=%d hostname=%d socket=%d "
               "setsockopt=%d\n",
               idx_startup, idx_hostname, idx_socket, idx_setsockopt);
  std::fflush(out);

  /* Before any ws2 call: lazy state. */
  static const uint16_t ws2_wide[] = {'w', 's', '2', '.', 'd',
                                      'l', 'l', 0};
  void *loaded_before = GetModuleHandleW(ws2_wide);
  std::fprintf(out, "DELAY before loaded=%p module_slot=%p\n",
               loaded_before, *info.module_slot);
  std::fflush(out);
  bool lazy = loaded_before == nullptr && *info.module_slot == nullptr &&
              idx_startup >= 0;
  for (int i = 0; i < info.count; ++i)
    lazy = slot_is_thunk(info, i) && lazy;
  check(0x02, "lazy-before", lazy);

  void *startup_slot_before =
      idx_startup >= 0 ? info.iat[idx_startup] : nullptr;
  void *hostname_slot_before =
      idx_hostname >= 0 ? info.iat[idx_hostname] : nullptr;

  /* First call: raw WSAStartup through the thunk. */
  stage("before-first-call");
  WINCE_WSADATA data;
  int rc = __wince_ws2_WSAStartup(0x0202, &data);
  std::fprintf(out, "DELAY first WSAStartup rc=%d\n", rc);
  std::fflush(out);
  check(0x04, "first-call", rc == 0);

  /* After it: this slot patched, module loaded, other slots not. */
  void *loaded_after = GetModuleHandleW(ws2_wide);
  std::fprintf(out,
               "DELAY after loaded=%p module_slot=%p "
               "startup_slot=%p (was %p) hostname_slot=%p (was %p)\n",
               loaded_after, *info.module_slot,
               idx_startup >= 0 ? info.iat[idx_startup] : nullptr,
               startup_slot_before,
               idx_hostname >= 0 ? info.iat[idx_hostname] : nullptr,
               hostname_slot_before);
  std::fflush(out);
  bool resolved = *info.module_slot != nullptr &&
                  loaded_after != nullptr && idx_startup >= 0 &&
                  info.iat[idx_startup] != startup_slot_before;
  if (idx_hostname >= 0)
    resolved = resolved &&
               info.iat[idx_hostname] == hostname_slot_before;
  check(0x08, "resolved-after", resolved);

  /* Second calls: same function again (direct now), a fresh
   * function (gethostname; rc informational), raw socket, and a
   * 5-argument setsockopt as its first call. */
  stage("second-calls");
  int rc2 = __wince_ws2_WSAStartup(0x0202, &data);
  char hostname[64];
  int host_rc = __wince_ws2_gethostname(hostname, sizeof(hostname));
  WINCE_SOCKET s = __wince_ws2_socket(AF_INET, SOCK_STREAM, 0);
  int one = 1;
  int opt_rc = s == WINCE_INVALID_SOCKET
                   ? -1
                   : __wince_ws2_setsockopt(
                         s, SOL_SOCKET, SO_REUSEADDR,
                         reinterpret_cast<const char *>(&one),
                         sizeof(one));
  int close_rc =
      s == WINCE_INVALID_SOCKET ? -1 : __wince_ws2_closesocket(s);
  std::fprintf(out,
               "DELAY second WSAStartup rc=%d gethostname rc=%d "
               "socket=%u setsockopt rc=%d closesocket rc=%d "
               "hostname_slot=%p\n",
               rc2, host_rc, s, opt_rc, close_rc,
               idx_hostname >= 0 ? info.iat[idx_hostname] : nullptr);
  std::fflush(out);
  bool second = rc2 == 0 && s != WINCE_INVALID_SOCKET && opt_rc == 0 &&
                close_rc == 0;
  if (idx_hostname >= 0)
    second = second && info.iat[idx_hostname] != hostname_slot_before;
  check(0x10, "second-calls", second);

  /* libc BSD layer over the same delay IAT. */
  stage("libc-socket");
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  int libc_close_rc = fd >= 0 ? close(fd) : -1;
  std::fprintf(out, "DELAY libc socket fd=%d close rc=%d\n", fd,
               libc_close_rc);
  std::fflush(out);
  check(0x20, "libc-socket", fd >= 0 && libc_close_rc == 0);

  int cleanup_rc = __wince_ws2_WSACleanup();
  std::fprintf(out, "DELAY WSACleanup rc=%d hook_calls=%d\n", cleanup_rc,
               hook_calls);
  std::fflush(out);
  check(0x40, "hook-not-called", hook_calls == 0);

  std::fprintf(out, "DELAY DONE pass=%d fail_mask=0x%x\n",
               fail_mask == 0 ? 1 : 0, fail_mask);
  std::fclose(out);
  return fail_mask == 0 ? 0 : 1;
#endif
}
