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
#include <cstdlib>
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

/* Where PE bytes are read from.  The first QEMU run of this sample
 * (artifact17) printed "DELAY BEGIN" and then died inside parse_pe
 * before its first marker line: the only operations in between were
 * dereferencing the image header page at __ImageBase+0x3c and the
 * informational GetModuleHandleW(nullptr) argument.  __ImageBase
 * itself is sound (the delay-fail variant's helper resolved its
 * descriptor name/INT through it, and the literal carries a HIGHLOW
 * relocation), fprintf/%p are proven by other samples, so the
 * header page is presumably not mapped readable by the CE loader
 * (whether CE maps PE headers was an explicitly unconfirmed point,
 * design/compiler-gaps.md D2-a).  parse_pe therefore probes with
 * VirtualQuery first -- printing the result, which settles the
 * question either way -- and only dereferences the header page if
 * it is committed and readable.  Otherwise it parses the same PE
 * from the executable file on disk (GetModuleFileNameW(nullptr));
 * descriptor fields and names come from the file, while the module
 * slot / IAT / INT pointers still address live section memory, so
 * every check below is unchanged in strength.  GetModuleHandleW
 * (nullptr) is called only at the end, behind its own marker: it
 * is informational and had never been exercised with a null
 * argument by a passing sample. */
struct PeSource {
  const uint8_t *base = nullptr; /* __ImageBase, live image */
  const uint8_t *file = nullptr; /* own exe bytes, if read from disk */
  size_t file_size = 0;
  struct Section {
    uint32_t va, vsize, raw, raw_size;
  } sections[16];
  int section_count = 0;
  uint32_t size_of_image = 0;

  bool from_file() const { return file != nullptr; }

  /* Pointer to `need` bytes at `rva` in the header/descriptor
   * source (live image or file), or nullptr if out of range. */
  const uint8_t *rva_ptr(uint32_t rva, uint32_t need) const {
    if (!from_file()) {
      if (rva >= size_of_image || need > size_of_image - rva)
        return nullptr;
      return base + rva;
    }
    for (int i = 0; i < section_count; ++i) {
      const Section &s = sections[i];
      uint32_t span = s.vsize > s.raw_size ? s.vsize : s.raw_size;
      if (rva >= s.va && rva - s.va < span) {
        size_t off = size_t(s.raw) + (rva - s.va);
        if (off > file_size || need > file_size - off)
          return nullptr;
        return file + off;
      }
    }
    if (rva < 0x1000 && size_t(rva) + need <= file_size)
      return file + rva; /* header page */
    return nullptr;
  }

  /* NUL-terminated string at `rva`, validated to terminate inside
   * the source, or nullptr. */
  const char *rva_name(uint32_t rva) const {
    const uint8_t *p = rva_ptr(rva, 1);
    if (!p)
      return nullptr;
    size_t limit = from_file() ? file_size - size_t(p - file)
                               : size_of_image - rva;
    for (size_t i = 0; i < limit; ++i)
      if (p[i] == '\0')
        return reinterpret_cast<const char *>(p);
    return nullptr;
  }
};

void probe_region(const char *what, const void *addr) {
  WINCE_MEMORY_BASIC_INFORMATION mbi;
  std::memset(&mbi, 0, sizeof(mbi));
  size_t rc = VirtualQuery(addr, &mbi, sizeof(mbi));
  std::fprintf(out,
               "DELAY pe probe %s addr=%p vq_rc=%u base=%p "
               "alloc_base=%p region=0x%x state=0x%x protect=0x%x "
               "type=0x%x\n",
               what, addr, unsigned(rc), mbi.base_address,
               mbi.allocation_base, unsigned(mbi.region_size),
               unsigned(mbi.state), unsigned(mbi.protect),
               unsigned(mbi.type));
  std::fflush(out);
}

/* Is the header page at `base` committed and readable?  Asks
 * VirtualQuery instead of dereferencing blindly. */
bool header_page_readable(const uint8_t *base) {
  WINCE_MEMORY_BASIC_INFORMATION mbi;
  std::memset(&mbi, 0, sizeof(mbi));
  if (VirtualQuery(base, &mbi, sizeof(mbi)) == 0)
    return false;
  const DWORD page_guard = 0x100; /* PAGE_GUARD, Win32 contract */
  return (mbi.state & WINCE_MEM_COMMIT) != 0 &&
         (mbi.protect & 0xff) != WINCE_PAGE_NOACCESS &&
         (mbi.protect & page_guard) == 0;
}

/* Read our own executable file into memory.  Returns false (with
 * markers printed) if the path cannot be obtained or read.
 *
 * The path stays wide end to end (CreateFileW/ReadFile).  Artifact18
 * proved why: the harness runs this exe as
 * \Storage Card\<katakana "app">\delay\AppMain.exe, and the previous
 * version narrowed GetModuleFileNameW's result to char with '?'
 * for every unit >= 0x80 before fopen, so it tried to open
 * \Storage Card\???\delay\AppMain.exe and the PE parse never got
 * its headers.  The marker below escapes non-ASCII units as
 * \uXXXX so the next result file shows the exact path that was
 * opened instead of another row of '?'. */
bool load_own_file(PeSource &src) {
  static WCHAR wide_path[260];
  std::fprintf(out, "DELAY pe stage module-file-name\n");
  std::fflush(out);
  DWORD n = GetModuleFileNameW(nullptr, wide_path, 260);
  if (n == 0 || n >= 260) {
    std::fprintf(out, "DELAY pe GetModuleFileNameW rc=%u error=%lu\n",
                 unsigned(n), (unsigned long)GetLastError());
    std::fflush(out);
    static const char fallback[] = "\\Storage Card\\delay-run.exe";
    n = 0;
    for (; fallback[n]; ++n)
      wide_path[n] = WCHAR(fallback[n]);
    wide_path[n] = 0;
  }
  char shown[260 * 6 + 1];
  size_t w = 0;
  for (DWORD i = 0; i < n; ++i) {
    WCHAR c = wide_path[i];
    if (c >= 0x20 && c < 0x7f) {
      shown[w++] = char(c);
    } else {
      static const char hex[] = "0123456789abcdef";
      shown[w++] = '\\';
      shown[w++] = 'u';
      for (int shift = 12; shift >= 0; shift -= 4)
        shown[w++] = hex[(c >> shift) & 0xf];
    }
  }
  shown[w] = '\0';
  std::fprintf(out, "DELAY pe own-file %s\n", shown);
  std::fflush(out);

  /* Share READ|WRITE (never the desktop DELETE bit, which this
   * device rejects -- see wince_api.h): the loader already holds
   * the running image open, and libc's fopen uses the same share
   * mode for ordinary files. */
  HANDLE h = CreateFileW(wide_path, WINCE_GENERIC_READ,
                         WINCE_FILE_SHARE_RW, nullptr,
                         WINCE_OPEN_EXISTING, WINCE_FILE_ATTRIBUTE_NORMAL,
                         nullptr);
  if (h == WINCE_INVALID_HANDLE_VALUE) {
    std::fprintf(out, "DELAY pe CreateFileW error=%lu\n",
                 (unsigned long)GetLastError());
    std::fflush(out);
    return false;
  }
  DWORD size_high = 0;
  SetLastError(WINCE_ERROR_SUCCESS);
  DWORD size = GetFileSize(h, &size_high);
  DWORD size_error = GetLastError();
  std::fprintf(out, "DELAY pe own-file size=%u high=%u error=%lu\n",
               unsigned(size), unsigned(size_high),
               (unsigned long)size_error);
  std::fflush(out);
  if (size_high != 0 || size == 0 || size > 16 * 1024 * 1024 ||
      (size == 0xffffffffu && size_error != WINCE_ERROR_SUCCESS)) {
    CloseHandle(h);
    return false;
  }
  uint8_t *buf = static_cast<uint8_t *>(std::malloc(size_t(size)));
  if (!buf) {
    std::fprintf(out, "DELAY pe own-file malloc FAIL\n");
    std::fflush(out);
    CloseHandle(h);
    return false;
  }
  DWORD done = 0;
  while (done < size) {
    DWORD got = 0;
    if (!ReadFile(h, buf + done, size - done, &got, nullptr) ||
        got == 0) {
      std::fprintf(out,
                   "DELAY pe ReadFile done=%u/%u error=%lu\n",
                   unsigned(done), unsigned(size),
                   (unsigned long)GetLastError());
      std::fflush(out);
      std::free(buf);
      CloseHandle(h);
      return false;
    }
    done += got;
  }
  CloseHandle(h);
  src.file = buf; /* intentionally leaked; names point into it */
  src.file_size = size_t(size);
  return true;
}

/* Parse our own PE headers: data directory 13 is the delay import
 * descriptor table, directory 1 the normal import table. */
DelayInfo parse_pe() {
  DelayInfo info;
  PeSource src;
  src.base = image_base();
  std::fprintf(out, "DELAY pe base=%p\n", (const void *)src.base);
  std::fflush(out);
  probe_region("header-page", src.base);
  probe_region("first-section", src.base + 0x1000);

  const uint8_t *hdr = nullptr;
  size_t hdr_size = 0;
  if (header_page_readable(src.base) && src.base[0] == 'M' &&
      src.base[1] == 'Z') {
    hdr = src.base;
    hdr_size = 0x1000;
    std::fprintf(out, "DELAY pe headers from memory\n");
  } else if (load_own_file(src) && src.file_size >= 0x40 &&
             src.file[0] == 'M' && src.file[1] == 'Z') {
    hdr = src.file;
    hdr_size = src.file_size;
    std::fprintf(out, "DELAY pe headers from file size=%u\n",
                 unsigned(src.file_size));
  } else {
    std::fprintf(out, "DELAY pe headers unavailable\n");
  }
  std::fflush(out);
  if (!hdr)
    return info;

  uint32_t pe_off = rd32(hdr + 0x3c);
  if (pe_off + 24 + 96 + 14 * 8 > hdr_size ||
      std::memcmp(hdr + pe_off, "PE\0\0", 4) != 0) {
    std::fprintf(out, "DELAY pe bad pe_off=0x%x\n", pe_off);
    std::fflush(out);
    return info;
  }
  const uint8_t *opt = hdr + pe_off + 24; /* PE32 optional header */
  info.size_of_image = rd32(opt + 56);
  src.size_of_image = info.size_of_image;
  uint32_t import_rva = rd32(opt + 96 + 1 * 8);
  uint32_t delay_rva = rd32(opt + 96 + 13 * 8);
  std::fprintf(out,
               "DELAY pe size_of_image=0x%x import_rva=0x%x "
               "delay_rva=0x%x\n",
               info.size_of_image, import_rva, delay_rva);
  std::fflush(out);

  if (src.from_file()) {
    uint32_t opt_size = uint16_t(rd32(hdr + pe_off + 20) & 0xffff);
    int nsec = int(rd32(hdr + pe_off + 6) & 0xffff);
    const uint8_t *sec = opt + opt_size;
    for (int i = 0; i < nsec && i < 16; ++i, sec += 40) {
      if (size_t(sec - hdr) + 40 > hdr_size)
        break;
      src.sections[src.section_count++] = {
          rd32(sec + 12), rd32(sec + 8), rd32(sec + 20),
          rd32(sec + 16)};
    }
  }

  if (import_rva) {
    for (int i = 0; i < 64; ++i) {
      const uint8_t *d = src.rva_ptr(import_rva + i * 20, 20);
      if (!d)
        break;
      uint32_t lookup = rd32(d), name_rva = rd32(d + 12),
               addr = rd32(d + 16);
      if (!lookup && !name_rva && !addr)
        break;
      const char *name = src.rva_name(name_rva);
      std::fprintf(out, "DELAY pe import %s\n", name ? name : "(bad)");
      if (name && name_is(name, "ws2.dll"))
        info.in_normal_imports = true;
    }
    std::fflush(out);
  }

  if (delay_rva) {
    for (int i = 0; i < 64; ++i) {
      const uint8_t *d = src.rva_ptr(delay_rva + i * 32, 32);
      if (!d)
        break;
      uint32_t attrs = rd32(d), name_rva = rd32(d + 4);
      if (!attrs && !name_rva && !rd32(d + 8) && !rd32(d + 12))
        break;
      /* Descriptor fields are RVAs when attrs bit0 is set, VAs
       * otherwise; normalize to RVAs for the source lookup, and
       * keep live pointers into section memory for the slots. */
      auto to_rva = [&](uint32_t field) {
        return (attrs & 1) ? field
                           : field - uint32_t(uintptr_t(src.base));
      };
      const char *name = src.rva_name(to_rva(name_rva));
      std::fprintf(out,
                   "DELAY pe delay-desc name=%s attrs=0x%x "
                   "module_rva=0x%x iat_rva=0x%x int_rva=0x%x\n",
                   name ? name : "(bad)", attrs, to_rva(rd32(d + 8)),
                   to_rva(rd32(d + 12)), to_rva(rd32(d + 16)));
      if (!name || !name_is(name, "ws2.dll"))
        continue;
      uint32_t module_rva = to_rva(rd32(d + 8));
      uint32_t iat_rva = to_rva(rd32(d + 12));
      uint32_t int_rva = to_rva(rd32(d + 16));
      if (module_rva >= info.size_of_image ||
          iat_rva >= info.size_of_image ||
          int_rva >= info.size_of_image) {
        std::fprintf(out, "DELAY pe delay-desc rva out of image\n");
        continue;
      }
      info.present = true;
      info.attributes = attrs;
      info.module_slot =
          reinterpret_cast<HMODULE *>(const_cast<uint8_t *>(src.base) +
                                      module_rva);
      info.iat = reinterpret_cast<void **>(
          const_cast<uint8_t *>(src.base) + iat_rva);
      info.int_table = reinterpret_cast<const uint32_t *>(src.base +
                                                          int_rva);
      while (info.count < 8192 && info.int_table[info.count] != 0)
        ++info.count;
      std::fprintf(out, "DELAY pe delay count=%d module_slot=%p\n",
                   info.count, *info.module_slot);
    }
    std::fflush(out);
  }

  /* Informational only, isolated behind markers (see PeSource
   * comment): never exercised with nullptr by a passing sample. */
  std::fprintf(out, "DELAY pe stage module-handle-null\n");
  std::fflush(out);
  std::fprintf(out, "DELAY pe module_handle_null=%p\n",
               (void *)GetModuleHandleW(nullptr));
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

  stage("parse-pe");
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
