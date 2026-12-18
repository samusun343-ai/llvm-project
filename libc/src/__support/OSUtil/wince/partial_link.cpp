//===-- WinCE link index (nlink / dangling hard links) ----------*- C++ -*-===//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//
// Emulated link bookkeeping over marker files.  Each target with
// links gets a sidecar "<target>.wince-links" listing
//   H <hardlink-path>
//   S <symlink-path>
// (resolved paths, one per line).  That maintains st_nlink
// (1 + H count) in any process, and lets unlink/rename of the
// original name keep hard links alive: unlink moves the content
// to a backing file in the same directory and rewrites the
// markers to point at it; rename rewrites markers/index to the
// new name.  Symlinks are not rewritten on target unlink/rename:
// a dangling symlink is correct POSIX behaviour.  Limits: the
// sidecar/backing files are visible to foreign processes (our
// directory listing hides them), and a target renamed by a
// foreign process leaves the index stale.

#include "src/__support/OSUtil/wince/partial_link.h"

#include "hdr/errno_macros.h"
#include "src/__support/OSUtil/wince/api.h"
#include "src/__support/OSUtil/wince/fd.h"
#include "src/__support/OSUtil/wince/heap.h"
#include "src/string/memory_utils/inline_memcpy.h"

#include <stddef.h>
#include <stdint.h>

namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace {
size_t str_len(const char *s) {
  size_t n = 0;
  while (s[n] != '\0')
    ++n;
  return n;
}
bool str_eq(const char *a, const char *b) {
  size_t i = 0;
  while (a[i] != '\0' && a[i] == b[i])
    ++i;
  return a[i] == b[i];
}
[[maybe_unused]] char *str_dup(const char *s) {
  size_t n = str_len(s);
  auto *out = static_cast<char *>(heap_alloc(n + 1));
  if (out != nullptr)
    inline_memcpy(out, s, n + 1);
  return out;
}
char *path_suffix(const char *path, const char *suffix) {
  size_t a = str_len(path), b = str_len(suffix);
  auto *out = static_cast<char *>(heap_alloc(a + b + 1));
  if (out == nullptr)
    return nullptr;
  inline_memcpy(out, path, a);
  inline_memcpy(out + a, suffix, b + 1);
  return out;
}
thread_local bool in_link_hook = false;

struct LinkEntry {
  int kind; // 3/4
  char path[1024];
};
// Heap-backed entry array: 64 entries on the stack would be a
// ~64 KiB frame (and its frame-size literal pool word trips the
// Thumb-2 contamination check as a false positive).
struct Entries {
  LinkEntry *p;
  Entries()
      : p(static_cast<LinkEntry *>(heap_alloc(sizeof(LinkEntry) * 64))) {}
  ~Entries() { heap_free(p); }
  Entries(const Entries &) = delete;
  Entries &operator=(const Entries &) = delete;
  operator LinkEntry *() { return p; }
  operator const LinkEntry *() const { return p; }
  LinkEntry &operator[](int i) { return p[i]; }
  const LinkEntry &operator[](int i) const { return p[i]; }
  bool ok() const { return p != nullptr; }
};
int load_index(const char *target, LinkEntry *entries, int cap) {
  if (entries == nullptr)
    return 0;
  char *index = path_suffix(target, ".wince-links");
  if (index == nullptr)
    return 0;
  auto fd = fd_open_flags(AT_FDCWD_VALUE, index, O_RDONLY_V);
  heap_free(index);
  if (!fd.has_value())
    return 0;
  char *buf = static_cast<char *>(heap_alloc(32768));
  if (buf == nullptr) {
    fd_close(fd.value());
    return 0;
  }
  size_t len = 0;
  for (;;) {
    IoResult r = fd_read(fd.value(), buf + len, 32768 - 1 - len);
    if (r.error != 0 || r.value == 0)
      break;
    len += r.value;
    if (len >= 32768 - 1)
      break;
  }
  fd_close(fd.value());
  buf[len] = '\0';
  int count = 0;
  char *p = buf;
  while (*p != '\0' && count < cap) {
    int kind = *p == 'H' ? 4 : *p == 'S' ? 3 : 0;
    char *line_end = p;
    while (*line_end != '\0' && *line_end != '\n')
      ++line_end;
    if (kind != 0 && p[1] == ' ') {
      size_t n = static_cast<size_t>(line_end - (p + 2));
      if (n > 0 && n < sizeof(entries[count].path)) {
        entries[count].kind = kind;
        inline_memcpy(entries[count].path, p + 2, n);
        entries[count].path[n] = '\0';
        ++count;
      }
    }
    p = *line_end == '\n' ? line_end + 1 : line_end;
  }
  heap_free(buf);
  return count;
}
bool store_index(const char *target, const LinkEntry *entries, int count) {
  char *index = path_suffix(target, ".wince-links");
  if (index == nullptr)
    return false;
  if (count == 0) {
    int error = 0;
    char *resolved = resolve_path(index, &error);
    if (resolved != nullptr) {
      in_link_hook = true;
      unlink_resolved(resolved);
      in_link_hook = false;
      heap_free(resolved);
    }
    heap_free(index);
    return true;
  }
  auto fd = fd_open_flags(AT_FDCWD_VALUE, index,
                          O_WRONLY_V | O_CREAT_V | O_TRUNC_V);
  heap_free(index);
  if (!fd.has_value())
    return false;
  bool ok = true;
  for (int i = 0; i < count && ok; ++i) {
    char line[1100];
    size_t pos = 0;
    line[pos++] = entries[i].kind == 4 ? 'H' : 'S';
    line[pos++] = ' ';
    size_t n = str_len(entries[i].path);
    inline_memcpy(line + pos, entries[i].path, n);
    pos += n;
    line[pos++] = '\n';
    size_t done = 0;
    while (done < pos) {
      IoResult r = fd_write(fd.value(), line + done, pos - done);
      if (r.error != 0 || r.value == 0) {
        ok = false;
        break;
      }
      done += r.value;
    }
  }
  fd_close(fd.value());
  return ok;
}
// Rewrite a hard-link marker to point at a new target.
bool rewrite_marker(const char *link_path, const char *new_target) {
  char text[1200];
  const char *prefix = ".wince-hardlink 1\n";
  size_t pos = 0;
  for (const char *p = prefix; *p != '\0'; ++p)
    text[pos++] = *p;
  for (const char *p = new_target; *p != '\0' && pos + 2 < sizeof(text);
       ++p)
    text[pos++] = *p;
  text[pos++] = '\n';
  text[pos] = '\0';
  // O_NOFOLLOW: open the marker file itself.  Without it the
  // open follows the marker to its target -- after unlink moved
  // the original to the backing file that target no longer
  // exists (ENOENT, marker never rewritten, hard link dangles),
  // and on rename it would truncate the target's content.
  auto fd = fd_open_flags(AT_FDCWD_VALUE, link_path,
                          O_WRONLY_V | O_TRUNC_V | O_NOFOLLOW_V);
  if (!fd.has_value())
    return false;
  IoResult r = fd_write(fd.value(), text, pos);
  fd_close(fd.value());
  return r.error == 0 && r.value == pos;
}
bool is_backing(const char *resolved) {
  const char *leaf = resolved;
  for (const char *p = resolved; *p != '\0'; ++p)
    if (*p == '/')
      leaf = p + 1;
  const char *prefix = ".wince-link-backing-";
  for (size_t i = 0; prefix[i] != '\0'; ++i)
    if (leaf[i] != prefix[i])
      return false;
  return true;
}
} // namespace

bool partial_link_is_sidecar(const char *name) {
  size_t n = str_len(name);
  const char *suffix = ".wince-links";
  size_t sn = str_len(suffix);
  if (n >= sn && str_eq(name + n - sn, suffix))
    return true;
  const char *prefix = ".wince-link-backing-";
  for (size_t i = 0; prefix[i] != '\0'; ++i)
    if (name[i] != prefix[i])
      return false;
  return true;
}
void partial_link_created(int kind, const char *target_resolved,
                          const char *link_resolved) {
  if (target_resolved == nullptr || link_resolved == nullptr)
    return;
  Entries entries;
  if (!entries.ok())
    return;
  int count = load_index(target_resolved, entries, 64);
  for (int i = 0; i < count; ++i)
    if (entries[i].kind == kind && str_eq(entries[i].path, link_resolved))
      return;
  if (count >= 64)
    return;
  entries[count].kind = kind;
  size_t n = str_len(link_resolved);
  if (n >= sizeof(entries[count].path))
    return;
  inline_memcpy(entries[count].path, link_resolved, n + 1);
  store_index(target_resolved, entries, count + 1);
}
uint32_t partial_link_nlink(const char *resolved) {
  if (resolved == nullptr)
    return 0;
  Entries entries;
  int count = load_index(resolved, entries, 64);
  if (count == 0)
    return 0;
  uint32_t hard = 0;
  for (int i = 0; i < count; ++i)
    if (entries[i].kind == 4)
      ++hard;
  return 1 + hard;
}
int partial_link_before_unlink(const char *resolved) {
  if (in_link_hook || resolved == nullptr)
    return 0;
  char target[1024];
  int kind = link_read_resolved(resolved, target, sizeof(target));
  if (kind == 3 || kind == 4) {
    // Removing a link: drop it from the target index; when the
    // last hard link to a backing file goes, remove the backing.
    int error = 0;
    char *target_resolved = link_target_resolved(resolved, target, &error);
    if (target_resolved != nullptr) {
      Entries entries;
      int count = load_index(target_resolved, entries, 64);
      int out = 0;
      int hard_left = 0;
      for (int i = 0; i < count; ++i) {
        if (entries[i].kind == kind &&
            str_eq(entries[i].path, resolved))
          continue;
        if (entries[i].kind == 4)
          ++hard_left;
        entries[out++] = entries[i];
      }
      store_index(target_resolved, entries, out);
      if (kind == 4 && hard_left == 0 && is_backing(target_resolved)) {
        in_link_hook = true;
        unlink_resolved(target_resolved);
        in_link_hook = false;
      }
      heap_free(target_resolved);
    }
    return 0; // marker itself unlinks normally
  }
  // Removing an original that still has hard links: move the
  // content to a backing file and retarget the markers, so the
  // hard links keep working (no dangling hard link).
  Entries entries;
  int count = load_index(resolved, entries, 64);
  int hard = 0;
  for (int i = 0; i < count; ++i)
    if (entries[i].kind == 4)
      ++hard;
  if (hard == 0) {
    if (count > 0)
      store_index(resolved, entries, 0); // only symlinks: index goes
    return 0;
  }
  // Backing name in the same directory, keyed by tick+hash.
  uint64_t h = 2166136261ULL; // FNV offset (32-bit, avoids Thumb literal-pool false positive)
  for (const char *p = resolved; *p != '\0'; ++p) {
    h ^= static_cast<unsigned char>(*p);
    h *= 16777619ULL; // FNV prime
  }
  char backing[1100];
  size_t dir_len = str_len(resolved);
  while (dir_len > 1 && resolved[dir_len - 1] != '/')
    --dir_len;
  inline_memcpy(backing, resolved, dir_len);
  size_t pos = dir_len;
  const char *prefix = ".wince-link-backing-";
  for (const char *p = prefix; *p != '\0'; ++p)
    backing[pos++] = *p;
  char digits[24];
  int nd = 0;
  uint64_t v = h ^ ::GetTickCount();
  do {
    digits[nd++] = "0123456789abcdef"[v & 15];
    v >>= 4;
  } while (v != 0);
  while (nd > 0)
    backing[pos++] = digits[--nd];
  backing[pos] = '\0';
  in_link_hook = true;
  int rc = move_file_resolved(resolved, backing);
  in_link_hook = false;
  if (rc != 0)
    return -rc;
  for (int i = 0; i < count; ++i)
    if (entries[i].kind == 4)
      rewrite_marker(entries[i].path, backing);
  // Index moves to the backing file (symlink entries dropped:
  // they pointed at the removed name and now dangle, correctly).
  Entries kept;
  int kept_count = 0;
  for (int i = 0; i < count; ++i)
    if (entries[i].kind == 4)
      kept[kept_count++] = entries[i];
  store_index(resolved, entries, 0);
  store_index(backing, kept, kept_count);
  return 1; // handled: original name is gone
}
int partial_link_before_rename(const char *old_resolved,
                               const char *new_resolved) {
  if (in_link_hook || old_resolved == nullptr || new_resolved == nullptr)
    return 0;
  char target[1024];
  int kind = link_read_resolved(old_resolved, target, sizeof(target));
  if (kind == 3 || kind == 4) {
    // Renaming a link: update its entry in the target index.
    int error = 0;
    char *target_resolved =
        link_target_resolved(old_resolved, target, &error);
    if (target_resolved != nullptr) {
      Entries entries;
      int count = load_index(target_resolved, entries, 64);
      for (int i = 0; i < count; ++i)
        if (entries[i].kind == kind &&
            str_eq(entries[i].path, old_resolved)) {
          size_t n = str_len(new_resolved);
          if (n < sizeof(entries[i].path))
            inline_memcpy(entries[i].path, new_resolved, n + 1);
        }
      store_index(target_resolved, entries, count);
      heap_free(target_resolved);
    }
    return 0;
  }
  // Renaming an original: hard-link markers follow to the new
  // name; symlinks keep pointing at the old name (POSIX).
  Entries entries;
  int count = load_index(old_resolved, entries, 64);
  if (count == 0)
    return 0;
  for (int i = 0; i < count; ++i)
    if (entries[i].kind == 4)
      rewrite_marker(entries[i].path, new_resolved);
  Entries kept;
  int kept_count = 0;
  for (int i = 0; i < count; ++i)
    if (entries[i].kind == 4)
      kept[kept_count++] = entries[i];
  store_index(old_resolved, entries, 0);
  store_index(new_resolved, kept, kept_count);
  return 1;
}
} // namespace wince
} // namespace LIBC_NAMESPACE_DECL
