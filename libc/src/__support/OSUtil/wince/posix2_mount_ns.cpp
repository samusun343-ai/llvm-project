//===-- WinCE mount table + namespaces (path layer) ---------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Items 6 and 7 of posix2.h.  The mount table lives in the path
// layer: fd.cpp's resolve_path() rewrites through it (weak hook),
// so every open/stat/exec through this libc sees mounts, bind
// mounts alias directories, tmpfs is a temp directory, proc/sysfs
// are populated synthetic directories, and MS_RDONLY is enforced
// at open (posix2_security.cpp's path check).  The table is
// persisted to a per-session file so spawned children inherit it;
// unshare(CLONE_NEWNS) snapshots it into a private file so later
// mounts stop propagating.  Foreign processes see the underlying
// tree -- the stated limit of a user-space mount table.
//
// Namespaces are descriptors (EXT fds) over this layer's
// registries: mount snapshot, UTS hostname, and identity values
// for pid/net/user/ipc that children inherit through the
// environment.  Isolation is exactly as strong as those
// registries; it is not kernel isolation and does not pretend to
// be (see sys/namespace.h).

#include "src/__support/OSUtil/wince/posix2_internal.h"

#include "src/__support/OSUtil/wince/process.h"

namespace LIBC_NAMESPACE_DECL {
namespace wince {
namespace posix2 {
namespace {

using namespace internal;

[[maybe_unused]] constexpr unsigned long MS_RDONLY_V = 1;
[[maybe_unused]] constexpr unsigned long MS_BIND_V = 4096;
[[maybe_unused]] constexpr unsigned long MS_REMOUNT_V = 32;
[[maybe_unused]] constexpr unsigned long MS_PRIVATE_V = 1ul << 18;
[[maybe_unused]] constexpr unsigned long MS_SHARED_V = 1ul << 20;
[[maybe_unused]] constexpr unsigned long MS_SLAVE_V = 1ul << 19;
[[maybe_unused]] constexpr unsigned long MS_REC_V = 16384;
[[maybe_unused]] constexpr int MNT_DETACH_V = 2;
[[maybe_unused]] constexpr int MNT_FORCE_V = 1;

struct Mount {
  char *target = nullptr; // resolved mountpoint
  char *source = nullptr; // resolved backing directory
  unsigned long flags = 0;
  Mount *next = nullptr;
};
Mount *mounts = nullptr;
bool mounts_loaded = false;
bool mounts_private = false;
thread_local bool in_mount_rewrite = false;
// Mount excluded from rewriting while resolving a mountpoint
// path for umount/remount (see find_mountpoint below).
thread_local const Mount *rewrite_exclude = nullptr;
volatile int32_t tmpfs_counter = 0;

char *mount_file_path() {
  char leaf[96] = "mounts-";
  size_t len = append_i32(leaf, 7, proc_self_sid());
  if (mounts_private) {
    leaf[len++] = '-';
    leaf[len] = '\0';
    append_i32(leaf, len, proc_self_pid());
  }
  return temp_file_path(leaf);
}

void save_mounts() {
  char *path = mount_file_path();
  if (path == nullptr)
    return;
  size_t cap = 4096, len = 0;
  auto *buf = static_cast<char *>(heap_alloc(cap));
  if (buf == nullptr) {
    heap_free(path);
    return;
  }
  for (Mount *mount = mounts; mount != nullptr; mount = mount->next) {
    size_t need = str_len(mount->target) + str_len(mount->source) + 32;
    if (len + need > cap) {
      auto *grown = static_cast<char *>(heap_alloc(cap * 2 + need));
      if (grown == nullptr)
        break;
      mem_copy(grown, buf, len);
      heap_free(buf);
      buf = grown;
      cap = cap * 2 + need;
    }
    auto append = [&](const char *text) {
      size_t n = str_len(text);
      mem_copy(buf + len, text, n);
      len += n;
    };
    append(mount->target);
    buf[len++] = '\t';
    append(mount->source);
    buf[len++] = '\t';
    buf[len] = '\0';
    len = append_i64(buf, len, static_cast<int64_t>(mount->flags));
    buf[len++] = '\n';
  }
  // write_file would re-enter resolve_path -> mount rewrite; the
  // guard in mount_rewrite makes that a no-op.
  in_mount_rewrite = true;
  write_file(path, buf, len, false);
  in_mount_rewrite = false;
  heap_free(buf);
  heap_free(path);
}

void load_mounts() {
  if (mounts_loaded)
    return;
  mounts_loaded = true;
  char *path = mount_file_path();
  if (path == nullptr)
    return;
  in_mount_rewrite = true;
  unsigned char *data = nullptr;
  size_t len = 0;
  int rc = read_file(path, &data, &len);
  in_mount_rewrite = false;
  heap_free(path);
  if (rc != 0 || len == 0) {
    heap_free(data);
    return;
  }
  auto *text = static_cast<char *>(heap_alloc(len + 1));
  if (text == nullptr) {
    heap_free(data);
    return;
  }
  mem_copy(text, data, len);
  text[len] = '\0';
  heap_free(data);
  char *p = text;
  while (*p != '\0') {
    char *line = p;
    while (*p != '\0' && *p != '\n')
      ++p;
    if (*p == '\n')
      *p++ = '\0';
    // target \t source \t flags
    char *tab1 = nullptr, *tab2 = nullptr;
    for (char *q = line; *q != '\0'; ++q)
      if (*q == '\t') {
        if (tab1 == nullptr)
          tab1 = q;
        else
          tab2 = q;
      }
    if (tab1 == nullptr || tab2 == nullptr)
      continue;
    *tab1 = '\0';
    *tab2 = '\0';
    auto *mount = static_cast<Mount *>(heap_alloc(sizeof(Mount)));
    if (mount == nullptr)
      break;
    *mount = Mount{};
    mount->target = str_dup(line);
    mount->source = str_dup(tab1 + 1);
    int64_t flags = 0;
    parse_i64(tab2 + 1, &flags);
    mount->flags = static_cast<unsigned long>(flags);
    mount->next = mounts;
    mounts = mount;
  }
  heap_free(text);
}

bool path_under(const char *path, const char *prefix) {
  size_t n = str_len(prefix);
  if (n == 1 && prefix[0] == '/')
    return path[0] == '/';
  if (!str_prefix(path, prefix))
    return false;
  return path[n] == '\0' || path[n] == '/';
}

Mount *find_mount(const char *resolved) {
  Mount *best = nullptr;
  size_t best_len = 0;
  for (Mount *mount = mounts; mount != nullptr; mount = mount->next) {
    if (mount == rewrite_exclude)
      continue;
    if (!path_under(resolved, mount->target))
      continue;
    size_t len = str_len(mount->target);
    if (best == nullptr || len >= best_len) {
      best = mount;
      best_len = len;
    }
  }
  return best;
}

// The mount whose mountpoint `target` names, or nullptr.
// Resolving the target normally rewrites the mountpoint itself
// through its own mount to the backing source, so the result
// never equals the stored target and umount/remount always
// failed EINVAL (measured: bind and tmpfs both).  Resolve once
// per candidate with that candidate excluded from rewriting:
// parent mounts still rewrite (nested mountpoints keep working),
// the candidate's own mount does not.
Mount *find_mountpoint(const char *target) {
  for (Mount *mount = mounts; mount != nullptr; mount = mount->next) {
    rewrite_exclude = mount;
    int error = 0;
    char *resolved = resolve_path(target, &error);
    rewrite_exclude = nullptr;
    if (resolved == nullptr)
      continue;
    bool match = str_eq(resolved, mount->target);
    heap_free(resolved);
    if (match)
      return mount;
  }
  return nullptr;
}

int populate_synthetic(const char *dir, const char *fstype) {
  mkdir_at(AT_FDCWD_VALUE, dir);
  if (str_eq(fstype, "proc")) {
    char *path = str_cat3(dir, "/version", "");
    if (path != nullptr) {
      const char *text = "WinCE (llvm-libc posix2 proc emulation)\n";
      write_file(path, text, str_len(text), false);
      heap_free(path);
    }
    path = str_cat3(dir, "/uptime", "");
    if (path != nullptr) {
      char text[64];
      size_t len = append_i64(text, 0, monotonic_ns() / 1000000000LL);
      text[len++] = '\n';
      text[len] = '\0';
      write_file(path, text, len, false);
      heap_free(path);
    }
    path = str_cat3(dir, "/cmdline", "");
    if (path != nullptr) {
      const char *exe = proc_executable_path(nullptr);
      if (exe != nullptr)
        write_file(path, exe, str_len(exe), false);
      heap_free(path);
    }
  }
  return 0;
}

} // namespace

char *mount_rewrite(const char *resolved, int *readonly_out) {
  if (readonly_out != nullptr)
    *readonly_out = 0;
  if (resolved == nullptr || in_mount_rewrite)
    return nullptr;
  load_mounts();
  if (mounts == nullptr)
    return nullptr;
  Mount *mount = find_mount(resolved);
  if (mount == nullptr)
    return nullptr;
  // Already inside the backing tree: do not rewrite again (bind
  // mounts of a parent over a child would otherwise loop).
  if (path_under(resolved, mount->source) &&
      !str_eq(mount->source, mount->target))
    return nullptr;
  if (readonly_out != nullptr)
    *readonly_out = (mount->flags & MS_RDONLY_V) != 0 ? 1 : 0;
  const char *rest = resolved + str_len(mount->target);
  if (str_eq(mount->target, "/"))
    rest = resolved;
  return str_cat3(mount->source, rest, "");
}

namespace internal {
// For the open-time check in posix2_security.cpp: is this
// (already rewritten) path under a read-only mount's backing tree?
bool mount_readonly_for(const char *resolved) {
  load_mounts();
  for (Mount *mount = mounts; mount != nullptr; mount = mount->next)
    if ((mount->flags & MS_RDONLY_V) != 0 &&
        path_under(resolved, mount->source))
      return true;
  return false;
}
} // namespace internal

int mount_impl(const char *source, const char *target, const char *fstype,
               unsigned long flags, const void *data) {
  checkpoint_syscall(21 /*mount*/, 0, 0, 0);
  (void)data;
  if (target == nullptr)
    return EINVAL;
  load_mounts();
  int error = 0;
  // Resolve the target without mount rewriting (it is the
  // mountpoint in the visible tree; resolve_path would rewrite it
  // through an existing parent mount, which is correct for nested
  // mounts, so keep resolve_path).
  char *resolved_target = resolve_path(target, &error);
  if (resolved_target == nullptr)
    return error;
  StatResult stat{};
  if (stat_at(AT_FDCWD_VALUE, resolved_target, &stat) != 0) {
    heap_free(resolved_target);
    return ENOENT;
  }

  if ((flags & MS_REMOUNT_V) != 0) {
    // resolved_target was rewritten through the mount itself;
    // identify the mountpoint by name instead (find_mountpoint).
    Mount *mount = find_mountpoint(target);
    if (mount == nullptr) {
      heap_free(resolved_target);
      return EINVAL;
    }
    mount->flags = (mount->flags & ~MS_RDONLY_V) | (flags & MS_RDONLY_V);
    save_mounts();
    heap_free(resolved_target);
    return 0;
  }
  if ((flags & (MS_PRIVATE_V | MS_SHARED_V | MS_SLAVE_V)) != 0 &&
      source == nullptr) {
    // Propagation type is recorded; with a per-session table the
    // observable difference is private-vs-shared persistence,
    // which unshare(CLONE_NEWNS) already implements.
    heap_free(resolved_target);
    return 0;
  }

  char *resolved_source = nullptr;
  bool synthetic = fstype != nullptr &&
                   (str_eq(fstype, "tmpfs") || str_eq(fstype, "ramfs") ||
                    str_eq(fstype, "proc") || str_eq(fstype, "sysfs") ||
                    str_eq(fstype, "devpts") || str_eq(fstype, "devtmpfs"));
  if (synthetic) {
    int32_t n = ::InterlockedIncrement(&tmpfs_counter);
    char leaf[96] = "mnt-";
    size_t len = append_i32(leaf, 4, proc_self_pid());
    leaf[len++] = '-';
    leaf[len] = '\0';
    append_i32(leaf, len, n);
    resolved_source = temp_file_path(leaf);
    if (resolved_source == nullptr) {
      heap_free(resolved_target);
      return ENOMEM;
    }
    populate_synthetic(resolved_source, fstype);
  } else {
    if (source == nullptr) {
      heap_free(resolved_target);
      return EINVAL;
    }
    resolved_source = resolve_path(source, &error);
    if (resolved_source == nullptr) {
      heap_free(resolved_target);
      return error;
    }
    if (stat_at(AT_FDCWD_VALUE, resolved_source, &stat) != 0) {
      heap_free(resolved_target);
      heap_free(resolved_source);
      return ENOENT;
    }
  }
  auto *mount = static_cast<Mount *>(heap_alloc(sizeof(Mount)));
  if (mount == nullptr) {
    heap_free(resolved_target);
    heap_free(resolved_source);
    return ENOMEM;
  }
  *mount = Mount{};
  mount->target = resolved_target;
  mount->source = resolved_source;
  mount->flags = flags;
  mount->next = mounts;
  mounts = mount;
  save_mounts();
  return 0;
}

int umount2_impl(const char *target, int flags) {
  checkpoint_syscall(22 /*umount2*/, 0, 0, 0);
  (void)flags; // MNT_FORCE/DETACH: table removal is already lazy
               // for open fds (they hold real paths).
  if (target == nullptr)
    return EINVAL;
  load_mounts();
  // Identify by mountpoint name, not by resolved path: resolving
  // rewrites the mountpoint through its own mount to the backing
  // source, which never equals the stored target.
  Mount *mount = find_mountpoint(target);
  if (mount == nullptr)
    return EINVAL; // not a mountpoint
  Mount **link = &mounts;
  while (*link != mount)
    link = &(*link)->next;
  Mount *dead = *link;
  *link = dead->next;
  heap_free(dead->target);
  heap_free(dead->source);
  heap_free(dead);
  save_mounts();
  return 0;
}

// --- namespaces --------------------------------------------------------------

namespace {
[[maybe_unused]] constexpr int CLONE_NEWNS_V = 0x00020000;
[[maybe_unused]] constexpr int CLONE_NEWUTS_V = 0x04000000;
[[maybe_unused]] constexpr int CLONE_NEWIPC_V = 0x08000000;
[[maybe_unused]] constexpr int CLONE_NEWUSER_V = 0x10000000;
[[maybe_unused]] constexpr int CLONE_NEWPID_V = 0x20000000;
[[maybe_unused]] constexpr int CLONE_NEWNET_V = 0x40000000;
[[maybe_unused]] constexpr int CLONE_NEWCGROUP_V = 0x02000000;

char ns_hostname[65] = {};
bool ns_hostname_set = false;
int32_t ns_ids[8] = {}; // by slot: ns,uts,ipc,user,pid,net,cgroup
volatile int32_t ns_counter = 0;

int ns_slot(int flag) {
  switch (flag) {
  case CLONE_NEWNS_V: return 0;
  case CLONE_NEWUTS_V: return 1;
  case CLONE_NEWIPC_V: return 2;
  case CLONE_NEWUSER_V: return 3;
  case CLONE_NEWPID_V: return 4;
  case CLONE_NEWNET_V: return 5;
  case CLONE_NEWCGROUP_V: return 6;
  default: return -1;
  }
}

struct NsPayload {
  int nstype = 0; // CLONE_NEW* flag
  int32_t id = 0;
  char hostname[65] = {};
  bool private_mounts = false;
};

void ns_destroy(void *payload) { heap_free(payload); }
int64_t ns_read(Object *, void *, size_t, int, int *error) {
  *error = EINVAL; // namespace descriptors are not readable streams
  return -1;
}
int ns_ready(Object *, int) { return 4; }
} // namespace

namespace internal {
const char *ns_hostname_or_null() {
  return ns_hostname_set ? ns_hostname : nullptr;
}
int ns_set_hostname(const char *name) {
  if (name == nullptr)
    return EINVAL;
  size_t n = str_len(name);
  if (n >= sizeof(ns_hostname))
    return ENAMETOOLONG;
  mem_copy(ns_hostname, name, n + 1);
  ns_hostname_set = true;
  return 0;
}
} // namespace internal

int unshare_impl(int flags) {
  checkpoint_syscall(272 /*unshare*/, static_cast<uint64_t>(flags), 0, 0);
  constexpr int KNOWN = CLONE_NEWNS_V | CLONE_NEWUTS_V | CLONE_NEWIPC_V |
                        CLONE_NEWUSER_V | CLONE_NEWPID_V | CLONE_NEWNET_V |
                        CLONE_NEWCGROUP_V | 0x00000100 /*CLONE_VM: no-op
                                                         here*/ |
                        0x00000400 /*CLONE_FS*/ | 0x00000800 /*CLONE_FILES*/;
  if ((flags & ~KNOWN) != 0)
    return EINVAL;
  load_mounts();
  if ((flags & CLONE_NEWNS_V) != 0 && !mounts_private) {
    // Snapshot: current table becomes private to this process.
    mounts_private = true;
    save_mounts();
  }
  if ((flags & CLONE_NEWUTS_V) != 0 && !ns_hostname_set) {
    // Start from the current hostname, then diverge privately.
    const char *current = getenv("WINCE_HOSTNAME");
    internal::ns_set_hostname(current != nullptr ? current : "wince");
  }
  const int all[] = {CLONE_NEWNS_V, CLONE_NEWUTS_V, CLONE_NEWIPC_V,
                     CLONE_NEWUSER_V, CLONE_NEWPID_V, CLONE_NEWNET_V,
                     CLONE_NEWCGROUP_V};
  const char *env_names[] = {"WINCE_NS_MNT", "WINCE_NS_UTS", "WINCE_NS_IPC",
                             "WINCE_NS_USER", "WINCE_NS_PID", "WINCE_NS_NET",
                             "WINCE_NS_CGROUP"};
  for (int i = 0; i < 7; ++i) {
    if ((flags & all[i]) == 0)
      continue;
    int32_t id = ::InterlockedIncrement(&ns_counter) + 1;
    ns_ids[i] = id;
    char text[24];
    append_i32(text, 0, id);
    // Children inherit the namespace identity through the spawn
    // descriptor's environment (AF_UNIX rendezvous root, mq/sem
    // name root and pid view key off these in their layers).
    setenv(env_names[i], text, 1);
  }
  return 0;
}

int namespace_fd_impl(int nstype, int flags) {
  checkpoint();
  int slot = ns_slot(nstype);
  if (slot < 0)
    return -EINVAL;
  auto *payload = static_cast<NsPayload *>(heap_alloc(sizeof(NsPayload)));
  if (payload == nullptr)
    return -ENOMEM;
  *payload = NsPayload{};
  payload->nstype = nstype;
  payload->id = ns_ids[slot];
  payload->private_mounts = mounts_private;
  if (ns_hostname_set)
    mem_copy(payload->hostname, ns_hostname, sizeof(payload->hostname));
  auto *obj = static_cast<Object *>(heap_alloc(sizeof(Object)));
  if (obj == nullptr) {
    heap_free(payload);
    return -ENOMEM;
  }
  *obj = Object{};
  obj->tag = ext_shim::TAG_NAMESPACE;
  obj->payload = payload;
  obj->destroy = ns_destroy;
  obj->read = ns_read;
  obj->ready = ns_ready;
  return alloc_object_fd(obj, flags & O_CLOEXEC_V, false, false,
                         nullptr);
}

int setns_impl(int fd, int nstype) {
  checkpoint_syscall(308 /*setns*/, static_cast<uint64_t>(fd), 0, 0);
  Object *obj = object_of_fd(fd, ext_shim::TAG_NAMESPACE);
  if (obj == nullptr)
    return fd_is_open(fd) ? EINVAL : EBADF;
  auto *payload = static_cast<NsPayload *>(obj->payload);
  if (nstype != 0 && nstype != payload->nstype)
    return EINVAL;
  int slot = ns_slot(payload->nstype);
  if (slot >= 0)
    ns_ids[slot] = payload->id;
  if (payload->nstype == CLONE_NEWUTS_V && payload->hostname[0] != '\0')
    internal::ns_set_hostname(payload->hostname);
  if (payload->nstype == CLONE_NEWNS_V) {
    // Joining a mount namespace adopts its snapshot file.  The
    // descriptor carries only the private flag in this layer, so
    // the snapshot is the session table as saved by its owner;
    // reload it.
    mounts_private = payload->private_mounts;
    while (mounts != nullptr) {
      Mount *dead = mounts;
      mounts = dead->next;
      heap_free(dead->target);
      heap_free(dead->source);
      heap_free(dead);
    }
    mounts_loaded = false;
    load_mounts();
  }
  return 0;
}

} // namespace posix2
} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

extern "C" char *__wince_posix2_mount_rewrite(const char *resolved,
                                              int *readonly_out) {
  return LIBC_NAMESPACE::wince::posix2::mount_rewrite(resolved,
                                                      readonly_out);
}
extern "C" const char *__wince_posix2_hostname(void) {
  return LIBC_NAMESPACE::wince::posix2::internal::ns_hostname_or_null();
}
// sethostname entrypoint (via ext.cpp's weak hook): writes the
// same UTS hostname state unshare(CLONE_NEWUTS) seeds and setns
// adopts, so the three stay consistent.  name need not be
// NUL-terminated within len; the nodename field holds 64 + NUL.
extern "C" int __wince_posix2_set_hostname(const char *name, size_t len) {
  if (name == nullptr)
    return EFAULT;
  if (len >= 65)
    return ENAMETOOLONG;
  char tmp[65];
  for (size_t i = 0; i < len; ++i)
    tmp[i] = name[i];
  tmp[len] = '\0';
  return LIBC_NAMESPACE::wince::posix2::internal::ns_set_hostname(tmp);
}
// /proc/self/ns/<type> (and /proc/<own-pid>/ns/<type>) open,
// via ext.cpp's weak open-special hook: returns a namespace
// descriptor fd for setns, -1 with *error set, or -2 when the
// path is not a namespace path.  namespace_fd_impl existed but
// nothing called it, so the standard setns idiom
// open("/proc/self/ns/uts") failed ENOENT (measured).  Another
// process's namespaces are not fabricable from this layer's
// per-process registries, so a foreign pid is ENOENT, stated.
extern "C" int __wince_posix2_namespace_open(const char *resolved,
                                             int flags, int *error) {
  using namespace LIBC_NAMESPACE::wince;
  using namespace LIBC_NAMESPACE::wince::posix2::internal;
  // Locate "/proc/" then require "<self|own-pid>/ns/<name>" to
  // the end of the path (resolved may carry a chroot prefix).
  const char *proc = nullptr;
  for (const char *p = resolved; *p != '\0'; ++p) {
    const char *needle = "/proc/";
    size_t i = 0;
    while (needle[i] != '\0' && p[i] == needle[i])
      ++i;
    if (needle[i] == '\0')
      proc = p + i;
  }
  if (proc == nullptr)
    return -2;
  const char *rest = nullptr;
  if (str_prefix(proc, "self/ns/")) {
    rest = proc + 8;
  } else {
    // Numeric pid: only our own namespaces exist here.
    int64_t pid = 0;
    const char *p = proc;
    bool digits = false;
    while (*p >= '0' && *p <= '9') {
      pid = pid * 10 + (*p - '0');
      ++p;
      digits = true;
    }
    if (!digits || !str_prefix(p, "/ns/"))
      return -2;
    if (pid != proc_self_pid()) {
      *error = ENOENT;
      return -1;
    }
    rest = p + 4;
  }
  struct NsName {
    const char *name;
    int flag;
  };
  const NsName names[] = {{"mnt", 0x00020000},    {"uts", 0x04000000},
                          {"ipc", 0x08000000},    {"user", 0x10000000},
                          {"pid", 0x20000000},    {"net", 0x40000000},
                          {"cgroup", 0x02000000}};
  int nstype = 0;
  for (const NsName &entry : names)
    if (str_eq(rest, entry.name))
      nstype = entry.flag;
  if (nstype == 0) {
    *error = ENOENT;
    return -1;
  }
  if ((flags & O_DIRECTORY_V) != 0) {
    *error = ENOTDIR;
    return -1;
  }
  if ((flags & O_ACCMODE_V) != 0) { // O_RDONLY only, as on Linux
    *error = EINVAL;
    return -1;
  }
  int fd = LIBC_NAMESPACE::wince::posix2::namespace_fd_impl(nstype,
                                                             flags);
  if (fd < 0) {
    *error = -fd;
    return -1;
  }
  return fd;
}
