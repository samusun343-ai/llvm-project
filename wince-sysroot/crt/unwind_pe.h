//===-- unwind_pe.h - PE image introspection for the unwind hub ---*- C -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Measured on device (QEMU probe30/31, 2026-12-13): the exe module
// cannot be reached through the module APIs on CE --
// GetModuleHandleW(NULL) returns 0x42, which GetProcAddressA/W
// rejects (ERROR_INVALID_PARAMETER), GetModuleHandleW on the exe
// file name or full path fails, and LoadLibraryW on the exe fails
// with ERROR_BAD_EXE_FORMAT.  So a DLL cannot discover the exe's
// __wince_unwind_hub_v1 export the desktop way, hub_state stayed 0,
// and cross-image exceptions wedged.
//
// What does work: VirtualQuery on any code pointer gives the
// allocation base of its image, and the PE headers at that base
// describe the image (sections, export directory).  This header
// provides the two lookups the hub needs on top of that:
//
//   * wince_pe_exidx_for_pc: the .exidx range of the image owning
//     a PC (unwind table discovery without registration), and
//   * wince_pe_find_export: resolve a named export in an image
//     (hub discovery from a foreign return address).
//
// Everything is bounds-checked against the image size and the
// section/export counts, allocates nothing, and calls no libc, so
// it is safe in loader context and during unwinding.  Include
// wince_api.h before this header (VirtualQuery declaration).
//
//===----------------------------------------------------------------------===//

#ifndef _WINCE_CRT_UNWIND_PE_H
#define _WINCE_CRT_UNWIND_PE_H

#include <stddef.h>
#include <stdint.h>

static inline uint16_t wince_pe_rd16(const unsigned char *p) {
  return (uint16_t)(p[0] | (p[1] << 8));
}
static inline uint32_t wince_pe_rd32(const unsigned char *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

/* Validate a PE32 image base; returns SizeOfImage or 0. */
static inline uint32_t wince_pe_image_size(uintptr_t base) {
  if (base == 0 || (base & 0xFFF) != 0)
    return 0;
  const unsigned char *img = (const unsigned char *)base;
  if (img[0] != 'M' || img[1] != 'Z')
    return 0;
  uint32_t lfanew = wince_pe_rd32(img + 0x3C);
  if (lfanew < 0x40 || lfanew > 0x1000)
    return 0;
  const unsigned char *nt = img + lfanew;
  if (nt[0] != 'P' || nt[1] != 'E' || nt[2] != 0 || nt[3] != 0)
    return 0;
  const unsigned char *opt = nt + 24; /* signature + file header */
  if (wince_pe_rd16(opt) != 0x10B)    /* PE32 */
    return 0;
  uint32_t size = wince_pe_rd32(opt + 56); /* SizeOfImage */
  if (size < 0x1000 || size > 0x10000000)
    return 0;
  return size;
}

/* Allocation base of the image containing addr, or 0.  The result
 * is validated as a PE image, so data allocations, stacks and
 * heaps (whose allocation base is not a PE header) return 0. */
static inline uintptr_t wince_pe_image_base(const void *addr) {
  if (addr == NULL)
    return 0;
  WINCE_MEMORY_BASIC_INFORMATION info;
  if (VirtualQuery(addr, &info, sizeof(info)) == 0)
    return 0;
  uintptr_t base = (uintptr_t)info.allocation_base;
  if (base == 0)
    return 0;
  /* The allocation base must itself be committed and readable
   * before we dereference it as a PE header: a stray stack word
   * can point into a reserved or guard region whose allocation
   * base is not readable, and faulting in loader context wedges
   * the load (dll sample, artifact28). */
  WINCE_MEMORY_BASIC_INFORMATION base_info;
  if (VirtualQuery((const void *)base, &base_info, sizeof(base_info)) == 0 ||
      base_info.state != 0x1000 /* MEM_COMMIT */ ||
      (base_info.protect & 0x100) != 0 /* PAGE_GUARD */ ||
      (base_info.protect & 0xFF) == 0x01 /* PAGE_NOACCESS */)
    return 0;
  uint32_t image_size = wince_pe_image_size(base);
  if (image_size == 0 || (uintptr_t)addr < base ||
      (uintptr_t)addr >= base + image_size)
    return 0;
  return base;
}

/* .exidx range of the image at base.  Returns 1 on success. */
static inline int wince_pe_exidx_range(uintptr_t base, uintptr_t *start,
                                       uintptr_t *end) {
  uint32_t image_size = wince_pe_image_size(base);
  if (image_size == 0)
    return 0;
  const unsigned char *img = (const unsigned char *)base;
  const unsigned char *nt = img + wince_pe_rd32(img + 0x3C);
  unsigned sections = wince_pe_rd16(nt + 6); /* NumberOfSections */
  unsigned opt_size = wince_pe_rd16(nt + 20);
  if (sections == 0 || sections > 96)
    return 0;
  const unsigned char *sec = nt + 24 + opt_size;
  for (unsigned i = 0; i < sections; ++i, sec += 40) {
    if (sec[0] != '.' || sec[1] != 'e' || sec[2] != 'x' || sec[3] != 'i' ||
        sec[4] != 'd' || sec[5] != 'x' || sec[6] != 0)
      continue;
    uint32_t vsize = wince_pe_rd32(sec + 8);
    uint32_t vaddr = wince_pe_rd32(sec + 12);
    if (vsize == 0 || (vsize % 8) != 0 || vaddr >= image_size ||
        vsize > image_size - vaddr)
      return 0;
    if (start != NULL)
      *start = base + vaddr;
    if (end != NULL)
      *end = base + vaddr + vsize;
    return 1;
  }
  return 0;
}

/* .exidx range of the image owning pc (Thumb bit ignored). */
static inline int wince_pe_exidx_for_pc(uintptr_t pc, uintptr_t *start,
                                        uintptr_t *end) {
  uintptr_t base = wince_pe_image_base((const void *)(pc & ~(uintptr_t)1));
  if (base == 0)
    return 0;
  uint32_t image_size = wince_pe_image_size(base);
  if ((pc & ~(uintptr_t)1) < base ||
      (pc & ~(uintptr_t)1) >= base + image_size)
    return 0;
  return wince_pe_exidx_range(base, start, end);
}

/* Resolve a named export in the image at base, or NULL.  Forwarded
 * exports (RVA inside the export directory) are not followed: the
 * hub export is a plain function in the exe image. */
static inline void *wince_pe_find_export(uintptr_t base, const char *name) {
  uint32_t image_size = wince_pe_image_size(base);
  if (image_size == 0 || name == NULL)
    return NULL;
  const unsigned char *img = (const unsigned char *)base;
  const unsigned char *nt = img + wince_pe_rd32(img + 0x3C);
  const unsigned char *opt = nt + 24;
  if (wince_pe_rd32(opt + 92) == 0) /* NumberOfRvaAndSizes */
    return NULL;
  uint32_t dir_rva = wince_pe_rd32(opt + 96); /* export directory */
  uint32_t dir_size = wince_pe_rd32(opt + 100);
  if (dir_rva == 0 || dir_rva >= image_size || dir_size < 40 ||
      dir_size > image_size - dir_rva)
    return NULL;
  const unsigned char *dir = img + dir_rva;
  uint32_t num_names = wince_pe_rd32(dir + 24);
  uint32_t addr_funcs = wince_pe_rd32(dir + 28);
  uint32_t addr_names = wince_pe_rd32(dir + 32);
  uint32_t addr_ordinals = wince_pe_rd32(dir + 36);
  if (num_names == 0 || num_names > 100000 || addr_funcs >= image_size ||
      addr_names >= image_size || addr_ordinals >= image_size ||
      num_names > (image_size - addr_names) / 4 ||
      num_names > (image_size - addr_ordinals) / 2)
    return NULL;
  for (uint32_t i = 0; i < num_names; ++i) {
    uint32_t name_rva = wince_pe_rd32(img + addr_names + i * 4);
    if (name_rva >= image_size)
      continue;
    const char *candidate = (const char *)(img + name_rva);
    size_t j = 0;
    while (name[j] != 0 && candidate[j] == name[j] &&
           name_rva + j < image_size)
      ++j;
    if (name[j] != 0 || candidate[j] != 0)
      continue;
    uint32_t ordinal = wince_pe_rd16(img + addr_ordinals + i * 2);
    if (ordinal >= wince_pe_rd32(dir + 20) /* NumberOfFunctions */ ||
        ordinal >= (image_size - addr_funcs) / 4)
      return NULL;
    uint32_t fn_rva = wince_pe_rd32(img + addr_funcs + ordinal * 4);
    if (fn_rva == 0 || fn_rva >= image_size ||
        (fn_rva >= dir_rva && fn_rva < dir_rva + dir_size))
      return NULL; /* absent or forwarded */
    return (void *)(base + fn_rva);
  }
  return NULL;
}

#endif /* _WINCE_CRT_UNWIND_PE_H */
