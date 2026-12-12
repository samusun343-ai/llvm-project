/* Host-only WinCE API shim for host_posix_test.c (NOT built for
 * WinCE).  Implements the coredll file/memory/loader entry points
 * file.c + posix.c + stdio.c use, on top of the host filesystem
 * under $WINCE_HOST_ROOT (default /tmp/wince-host-root), so the
 * POSIX layer's logic (path resolution, stat/dir snapshot, mmap
 * writeback, dlopen error paths, rename-replace) runs for real.
 * WinCE semantics that differ from the host are emulated where the
 * layer depends on them: MoveFileW refuses to replace, FindFirstFileW
 * on an empty directory fails with ERROR_FILE_NOT_FOUND, paths are
 * UTF-16 with '\\' separators.  Device/QEMU behaviour (FIND_DATA
 * layout, named-export resolution, VirtualAlloc protection) is
 * separate and still required -- that is posix_run.cpp's job. */

#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#include "../../crt/wince_api.h"

static _Thread_local DWORD last_error;

DWORD GetLastError(void) { return last_error; }
void SetLastError(DWORD code) { last_error = code; }

static DWORD win32_from_errno(int e) {
  switch (e) {
  case ENOENT: return 2;
  case EACCES: case EPERM: case EISDIR: return 5;
  case EBADF: return 6;
  case ENOMEM: return 8;
  case ENOSPC: return 112;
  case EEXIST: return 183;
  case ENOTEMPTY: return 145;
  case EINVAL: case ENAMETOOLONG: return 87;
  case ENOTDIR: return 3;
  default: return 87;
  }
}

static void set_last_from_errno(void) {
  last_error = win32_from_errno(errno);
}

static const char *host_root(void) {
  const char *root = getenv("WINCE_HOST_ROOT");
  return root != NULL ? root : "/tmp/wince-host-root";
}

/* UTF-16 '\\'-path -> host path under the root.  Caller frees. */
static char *host_path(const WCHAR *wide) {
  char utf8[1024];
  size_t w = 0;
  for (size_t i = 0; wide[i] != 0 && w + 4 < sizeof(utf8); ++i) {
    uint32_t cp = wide[i];
    if (cp >= 0xD800 && cp <= 0xDBFF && wide[i + 1] >= 0xDC00 &&
        wide[i + 1] <= 0xDFFF) {
      cp = 0x10000 + ((cp - 0xD800) << 10) + (wide[i + 1] - 0xDC00);
      ++i;
    }
    if (cp == '\\')
      cp = '/';
    if (cp < 0x80) {
      utf8[w++] = (char)cp;
    } else if (cp < 0x800) {
      utf8[w++] = (char)(0xC0 | (cp >> 6));
      utf8[w++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
      utf8[w++] = (char)(0xE0 | (cp >> 12));
      utf8[w++] = (char)(0x80 | ((cp >> 6) & 0x3F));
      utf8[w++] = (char)(0x80 | (cp & 0x3F));
    } else {
      utf8[w++] = (char)(0xF0 | (cp >> 18));
      utf8[w++] = (char)(0x80 | ((cp >> 12) & 0x3F));
      utf8[w++] = (char)(0x80 | ((cp >> 6) & 0x3F));
      utf8[w++] = (char)(0x80 | (cp & 0x3F));
    }
  }
  utf8[w] = '\0';
  const char *root = host_root();
  char *out = (char *)malloc(strlen(root) + strlen(utf8) + 2);
  sprintf(out, "%s%s", root, utf8);
  return out;
}

void host_posix_setup(void) {
  char cmd[1200];
  snprintf(cmd, sizeof(cmd), "rm -rf %s && mkdir -p '%s/Storage Card'",
           host_root(), host_root());
  if (system(cmd) != 0)
    fprintf(stderr, "host_posix_setup failed\n");
}

/* --- files --- */

struct shim_file {
  int fd;
  char *path;
  struct shim_file *next;
};

/* Open shim files, so DeleteFileW can reproduce CE sharing
 * semantics: no FILE_SHARE_DELETE exists there, so deleting a
 * file with an open handle fails with ERROR_SHARING_VIOLATION,
 * while MoveFileW still moves it (and the handle follows). */
static struct shim_file *open_shim_files;

HANDLE CreateFileW(const WCHAR *name, DWORD access, DWORD share,
                   void *security, DWORD disposition, DWORD attrs,
                   HANDLE template_file) {
  (void)security; (void)attrs; (void)template_file;
  /* CE share mode is READ|WRITE only; the desktop DELETE bit (or
   * any other bit) makes the open fail outright -- QEMU
   * artifact12/13, where every libc fopen returned NULL.  The
   * exact device error code is unmeasured; 87 is the shim's. */
  if (share & ~(WINCE_FILE_SHARE_READ | WINCE_FILE_SHARE_WRITE)) {
    last_error = 87; /* ERROR_INVALID_PARAMETER */
    return WINCE_INVALID_HANDLE_VALUE;
  }
  char *path = host_path(name);
  struct stat st;
  if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
    free(path);
    last_error = 5;
    return WINCE_INVALID_HANDLE_VALUE;
  }
  int flags = (access & WINCE_GENERIC_WRITE)
                  ? ((access & WINCE_GENERIC_READ) ? O_RDWR : O_WRONLY)
                  : O_RDONLY;
  switch (disposition) {
  case WINCE_CREATE_NEW: flags |= O_CREAT | O_EXCL; break;
  case WINCE_CREATE_ALWAYS: flags |= O_CREAT | O_TRUNC; break;
  case WINCE_OPEN_ALWAYS: flags |= O_CREAT; break;
  case WINCE_TRUNCATE_EXISTING: flags |= O_TRUNC; break;
  default: break;
  }
  int fd = open(path, flags, 0644);
  if (fd < 0) {
    set_last_from_errno();
    free(path);
    return WINCE_INVALID_HANDLE_VALUE;
  }
  struct shim_file *f = (struct shim_file *)malloc(sizeof(*f));
  f->fd = fd;
  f->path = path;
  f->next = open_shim_files;
  open_shim_files = f;
  return f;
}

BOOL ReadFile(HANDLE file, void *buf, DWORD to_read, DWORD *nread,
              void *overlapped) {
  (void)overlapped;
  ssize_t n = read(((struct shim_file *)file)->fd, buf, to_read);
  if (n < 0) {
    set_last_from_errno();
    return 0;
  }
  *nread = (DWORD)n;
  return 1;
}

BOOL WriteFile(HANDLE file, const void *buf, DWORD to_write,
               DWORD *nwritten, void *overlapped) {
  (void)overlapped;
  ssize_t n = write(((struct shim_file *)file)->fd, buf, to_write);
  if (n < 0) {
    set_last_from_errno();
    return 0;
  }
  *nwritten = (DWORD)n;
  return 1;
}

BOOL CloseHandle(HANDLE handle) {
  struct shim_file *f = (struct shim_file *)handle;
  struct shim_file **link = &open_shim_files;
  while (*link != NULL && *link != f)
    link = &(*link)->next;
  if (*link == f)
    *link = f->next;
  int rc = close(f->fd);
  free(f->path);
  free(f);
  if (rc != 0)
    set_last_from_errno();
  return rc == 0;
}

DWORD SetFilePointer(HANDLE file, int32_t distance_low,
                     int32_t *distance_high, DWORD move_method) {
  int64_t dist = distance_low;
  if (distance_high != NULL)
    dist |= (int64_t)(uint32_t)*distance_high << 32;
  int whence = move_method == WINCE_FILE_BEGIN   ? SEEK_SET
               : move_method == WINCE_FILE_CURRENT ? SEEK_CUR
                                                   : SEEK_END;
  off_t pos = lseek(((struct shim_file *)file)->fd, (off_t)dist, whence);
  if (pos < 0) {
    set_last_from_errno();
    return WINCE_INVALID_SET_FILE_POINTER;
  }
  if (distance_high != NULL)
    *distance_high = (int32_t)((uint64_t)pos >> 32);
  last_error = 0;
  return (DWORD)pos;
}

BOOL FlushFileBuffers(HANDLE file) {
  int rc = fsync(((struct shim_file *)file)->fd);
  if (rc != 0)
    set_last_from_errno();
  return rc == 0;
}

BOOL SetEndOfFile(HANDLE file) {
  int fd = ((struct shim_file *)file)->fd;
  off_t pos = lseek(fd, 0, SEEK_CUR);
  int rc = pos < 0 ? -1 : ftruncate(fd, pos);
  if (rc != 0)
    set_last_from_errno();
  return rc == 0;
}

static DWORD attrs_from_stat(const struct stat *st) {
  DWORD attrs = S_ISDIR(st->st_mode) ? WINCE_FILE_ATTRIBUTE_DIRECTORY
                                     : WINCE_FILE_ATTRIBUTE_ARCHIVE;
  if (!(st->st_mode & 0222))
    attrs |= WINCE_FILE_ATTRIBUTE_READONLY;
  return attrs;
}

DWORD GetFileAttributesW(const WCHAR *name) {
  char *path = host_path(name);
  struct stat st;
  int rc = stat(path, &st);
  free(path);
  if (rc != 0) {
    set_last_from_errno();
    return WINCE_INVALID_FILE_ATTRIBUTES;
  }
  return attrs_from_stat(&st);
}

BOOL SetFileAttributesW(const WCHAR *name, DWORD attrs) {
  char *path = host_path(name);
  struct stat st;
  if (stat(path, &st) != 0) {
    set_last_from_errno();
    free(path);
    return 0;
  }
  mode_t mode = S_ISDIR(st.st_mode) ? 0755 : 0644;
  if (attrs & WINCE_FILE_ATTRIBUTE_READONLY)
    mode = S_ISDIR(st.st_mode) ? 0555 : 0444;
  int rc = chmod(path, mode);
  free(path);
  if (rc != 0)
    set_last_from_errno();
  return rc == 0;
}

BOOL DeleteFileW(const WCHAR *name) {
  char *path = host_path(name);
  for (struct shim_file *f = open_shim_files; f != NULL; f = f->next) {
    if (strcmp(f->path, path) == 0) {
      free(path);
      last_error = 32; /* ERROR_SHARING_VIOLATION: no share-delete */
      return 0;
    }
  }
  int rc = unlink(path);
  free(path);
  if (rc != 0)
    set_last_from_errno();
  return rc == 0;
}

BOOL MoveFileW(const WCHAR *old_name, const WCHAR *new_name) {
  char *from = host_path(old_name);
  char *to = host_path(new_name);
  struct stat st;
  if (stat(to, &st) == 0) { /* WinCE: no replace */
    free(from);
    free(to);
    last_error = 183;
    return 0;
  }
  int rc = rename(from, to);
  if (rc == 0) {
    /* CE moves in-use files; open handles follow the new name. */
    for (struct shim_file *f = open_shim_files; f != NULL; f = f->next) {
      if (strcmp(f->path, from) == 0) {
        free(f->path);
        f->path = strdup(to);
      }
    }
  }
  free(from);
  free(to);
  if (rc != 0)
    set_last_from_errno();
  return rc == 0;
}

BOOL CreateDirectoryW(const WCHAR *name, void *security) {
  (void)security;
  char *path = host_path(name);
  int rc = mkdir(path, 0755);
  free(path);
  if (rc != 0)
    set_last_from_errno();
  return rc == 0;
}

BOOL RemoveDirectoryW(const WCHAR *name) {
  char *path = host_path(name);
  int rc = rmdir(path);
  free(path);
  if (rc != 0)
    set_last_from_errno();
  return rc == 0;
}

static WINCE_FILETIME filetime_from_timespec(struct timespec ts) {
  int64_t v = (int64_t)ts.tv_sec * 10000000LL + ts.tv_nsec / 100 +
              116444736000000000LL;
  WINCE_FILETIME ft;
  ft.low = (DWORD)(uint64_t)v;
  ft.high = (DWORD)((uint64_t)v >> 32);
  return ft;
}

static struct timespec timespec_from_filetime(WINCE_FILETIME ft) {
  int64_t v = ((int64_t)ft.high << 32) | ft.low;
  int64_t u = v - 116444736000000000LL;
  struct timespec ts = {(time_t)(u / 10000000LL),
                        (long)((u % 10000000LL) * 100)};
  return ts;
}

BOOL GetFileInformationByHandle(HANDLE file,
                                WINCE_BY_HANDLE_FILE_INFORMATION *info) {
  struct stat st;
  if (fstat(((struct shim_file *)file)->fd, &st) != 0) {
    set_last_from_errno();
    return 0;
  }
  memset(info, 0, sizeof(*info));
  info->file_attributes = attrs_from_stat(&st);
  info->creation_time = filetime_from_timespec(st.st_ctim);
  info->last_access_time = filetime_from_timespec(st.st_atim);
  info->last_write_time = filetime_from_timespec(st.st_mtim);
  info->volume_serial_number = (DWORD)st.st_dev;
  info->file_size_high = (DWORD)((uint64_t)st.st_size >> 32);
  info->file_size_low = (DWORD)st.st_size;
  info->number_of_links = (DWORD)st.st_nlink;
  info->file_index_high = (DWORD)((uint64_t)st.st_ino >> 32);
  info->file_index_low = (DWORD)st.st_ino;
  return 1;
}

BOOL GetFileTime(HANDLE file, WINCE_FILETIME *creation,
                 WINCE_FILETIME *last_access, WINCE_FILETIME *last_write) {
  struct stat st;
  if (fstat(((struct shim_file *)file)->fd, &st) != 0) {
    set_last_from_errno();
    return 0;
  }
  if (creation != NULL)
    *creation = filetime_from_timespec(st.st_ctim);
  if (last_access != NULL)
    *last_access = filetime_from_timespec(st.st_atim);
  if (last_write != NULL)
    *last_write = filetime_from_timespec(st.st_mtim);
  return 1;
}

BOOL SetFileTime(HANDLE file, const WINCE_FILETIME *creation,
                 const WINCE_FILETIME *last_access,
                 const WINCE_FILETIME *last_write) {
  (void)creation;
  struct shim_file *f = (struct shim_file *)file;
  struct stat st;
  if (fstat(f->fd, &st) != 0) {
    set_last_from_errno();
    return 0;
  }
  struct timespec ts[2] = {st.st_atim, st.st_mtim};
  if (last_access != NULL)
    ts[0] = timespec_from_filetime(*last_access);
  if (last_write != NULL)
    ts[1] = timespec_from_filetime(*last_write);
  int rc = futimens(f->fd, ts);
  if (rc != 0)
    set_last_from_errno();
  return rc == 0;
}

BOOL GetDiskFreeSpaceExW(const WCHAR *directory, uint64_t *free_available,
                         uint64_t *total_bytes, uint64_t *total_free) {
  char *path = host_path(directory);
  struct statvfs vfs;
  int rc = statvfs(path, &vfs);
  free(path);
  if (rc != 0) {
    set_last_from_errno();
    return 0;
  }
  *free_available = vfs.f_bavail * vfs.f_frsize;
  *total_bytes = vfs.f_blocks * vfs.f_frsize;
  *total_free = vfs.f_bfree * vfs.f_frsize;
  return 1;
}

/* --- find --- */

struct shim_find {
  DIR *dir;
  char *dir_path;
  int exact; /* pattern was a plain path, single entry */
  int done;
};

static void fill_find_data(WINCE_FIND_DATA *data, const char *dir_path,
                           const char *name) {
  memset(data, 0, sizeof(*data));
  char full[1200];
  snprintf(full, sizeof(full), "%s/%s", dir_path, name);
  struct stat st;
  if (stat(full, &st) == 0) {
    data->file_attributes = attrs_from_stat(&st);
    data->creation_time = filetime_from_timespec(st.st_ctim);
    data->last_access_time = filetime_from_timespec(st.st_atim);
    data->last_write_time = filetime_from_timespec(st.st_mtim);
    data->file_size_high = (DWORD)((uint64_t)st.st_size >> 32);
    data->file_size_low = (DWORD)st.st_size;
  }
  size_t w = 0;
  for (const unsigned char *p = (const unsigned char *)name;
       *p != 0 && w < 259;) {
    uint32_t cp = *p++;
    if (cp >= 0xC0 && *p != 0) {
      int extra = cp >= 0xF0 ? 3 : cp >= 0xE0 ? 2 : 1;
      cp &= extra == 3 ? 0x07 : extra == 2 ? 0x0F : 0x1F;
      for (int i = 0; i < extra && *p != 0; ++i)
        cp = (cp << 6) | (*p++ & 0x3F);
    }
    if (cp >= 0x10000) {
      cp -= 0x10000;
      data->file_name[w++] = (WCHAR)(0xD800 + (cp >> 10));
      data->file_name[w++] = (WCHAR)(0xDC00 + (cp & 0x3F));
    } else {
      data->file_name[w++] = (WCHAR)cp;
    }
  }
  data->file_name[w] = 0;
}

static BOOL find_next_entry(struct shim_find *find, WINCE_FIND_DATA *data) {
  if (find->exact) {
    if (find->done) {
      last_error = 18;
      return 0;
    }
    find->done = 1;
    const char *slash = strrchr(find->dir_path, '/');
    const char *name = slash != NULL ? slash + 1 : find->dir_path;
    char parent[1200];
    snprintf(parent, sizeof(parent), "%.*s",
             slash != NULL ? (int)(slash - find->dir_path) : 0,
             find->dir_path);
    fill_find_data(data, parent[0] != 0 ? parent : "/", name);
    return 1;
  }
  struct dirent *e;
  while ((e = readdir(find->dir)) != NULL) {
    if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
      continue;
    fill_find_data(data, find->dir_path, e->d_name);
    return 1;
  }
  last_error = 18;
  return 0;
}

HANDLE FindFirstFileW(const WCHAR *pattern, WINCE_FIND_DATA *find_data) {
  char *path = host_path(pattern);
  struct shim_find *find = (struct shim_find *)calloc(1, sizeof(*find));
  size_t len = strlen(path);
  if (len >= 2 && strcmp(path + len - 2, "/*") == 0) {
    path[len - 2] = '\0';
    find->dir_path = path;
    find->dir = opendir(path[0] != 0 ? path : "/");
    if (find->dir == NULL) {
      set_last_from_errno();
      free(find->dir_path);
      free(find);
      return WINCE_INVALID_HANDLE_VALUE;
    }
  } else {
    struct stat st;
    if (stat(path, &st) != 0) {
      set_last_from_errno();
      free(path);
      free(find);
      return WINCE_INVALID_HANDLE_VALUE;
    }
    find->exact = 1;
    find->dir_path = path;
  }
  if (!find_next_entry(find, find_data)) {
    last_error = 2; /* empty directory: ERROR_FILE_NOT_FOUND */
    if (find->dir != NULL)
      closedir(find->dir);
    free(find->dir_path);
    free(find);
    return WINCE_INVALID_HANDLE_VALUE;
  }
  return find;
}

BOOL FindNextFileW(HANDLE find, WINCE_FIND_DATA *find_data) {
  return find_next_entry((struct shim_find *)find, find_data);
}

BOOL FindClose(HANDLE find) {
  struct shim_find *f = (struct shim_find *)find;
  if (f->dir != NULL)
    closedir(f->dir);
  free(f->dir_path);
  free(f);
  return 1;
}

/* --- virtual memory --- */

struct shim_alloc {
  void *base;
  size_t len;
  struct shim_alloc *next;
};
static struct shim_alloc *allocs;

void *VirtualAlloc(void *addr, size_t size, DWORD alloc_type,
                   DWORD protect) {
  (void)alloc_type;
  int prot = protect == WINCE_PAGE_NOACCESS ? PROT_NONE
             : protect == WINCE_PAGE_READONLY ? PROT_READ
             : protect == WINCE_PAGE_EXECUTE_READWRITE
                 ? PROT_READ | PROT_WRITE | PROT_EXEC
                 : PROT_READ | PROT_WRITE;
  void *base = mmap(addr, size, prot, MAP_PRIVATE | MAP_ANONYMOUS,
                    -1, 0);
  if (base == MAP_FAILED) {
    last_error = 8;
    return NULL;
  }
  struct shim_alloc *a = (struct shim_alloc *)malloc(sizeof(*a));
  a->base = base;
  a->len = size;
  a->next = allocs;
  allocs = a;
  return base;
}

BOOL VirtualFree(void *addr, size_t size, DWORD free_type) {
  (void)size;
  (void)free_type;
  struct shim_alloc **pp = &allocs;
  while (*pp != NULL) {
    if ((*pp)->base == addr) {
      struct shim_alloc *dead = *pp;
      *pp = dead->next;
      munmap(dead->base, dead->len);
      free(dead);
      return 1;
    }
    pp = &(*pp)->next;
  }
  last_error = 87;
  return 0;
}

BOOL VirtualProtect(void *addr, size_t size, DWORD new_protect,
                    DWORD *old_protect) {
  int prot = new_protect == WINCE_PAGE_NOACCESS ? PROT_NONE
             : new_protect == WINCE_PAGE_READONLY ? PROT_READ
             : new_protect == WINCE_PAGE_EXECUTE_READWRITE
                 ? PROT_READ | PROT_WRITE | PROT_EXEC
                 : PROT_READ | PROT_WRITE;
  if (old_protect != NULL)
    *old_protect = WINCE_PAGE_READWRITE;
  int rc = mprotect(addr, size, prot);
  if (rc != 0)
    set_last_from_errno();
  return rc == 0;
}

/* --- loader --- */

static int coredll_module;
static int main_module;
static int sleep_calls;

static void shim_sleep(DWORD ms) {
  sleep_calls++;
  struct timespec ts = {ms / 1000, (long)(ms % 1000) * 1000000L};
  nanosleep(&ts, NULL);
}

int host_posix_sleep_calls(void) { return sleep_calls; }

/* Direct Sleep/GetTickCount for libc internals (unlink backoff,
 * trash naming).  Deliberately not counted in sleep_calls, which
 * measures dlsym("Sleep") calls by the test itself. */
void Sleep(DWORD ms) {
  struct timespec ts = {ms / 1000, (long)(ms % 1000) * 1000000L};
  nanosleep(&ts, NULL);
}

DWORD GetTickCount(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (DWORD)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

HMODULE LoadLibraryW(const WCHAR *name) {
  char buf[256];
  size_t w = 0;
  for (size_t i = 0; name[i] != 0 && w + 1 < sizeof(buf); ++i)
    buf[w++] = (char)name[i];
  buf[w] = '\0';
  if (strstr(buf, "coredll.dll") != NULL)
    return &coredll_module;
  last_error = 126;
  return NULL;
}

BOOL FreeLibrary(HMODULE module) {
  (void)module;
  return 1;
}

HMODULE GetModuleHandleW(const WCHAR *name) {
  if (name == NULL)
    return &main_module;
  char buf[256];
  size_t w = 0;
  for (size_t i = 0; name[i] != 0 && w + 1 < sizeof(buf); ++i)
    buf[w++] = (char)name[i];
  buf[w] = '\0';
  if (strstr(buf, "coredll.dll") != NULL)
    return &coredll_module;
  last_error = 126;
  return NULL;
}

void *GetProcAddressA(HMODULE module, const char *name) {
  if (module == &coredll_module && strcmp(name, "Sleep") == 0)
    return (void *)shim_sleep;
  last_error = 127;
  return NULL;
}

void *GetProcAddressW(HMODULE module, const WCHAR *name) {
  if (module == &coredll_module && (uintptr_t)name == 496)
    return (void *)shim_sleep;
  last_error = 127;
  return NULL;
}

void OutputDebugStringW(const WCHAR *str) {
  for (size_t i = 0; str[i] != 0; ++i)
    fputc(str[i] < 0x80 ? (int)str[i] : '?', stderr);
}
