//===-- posix_run.cpp - Phase 2c POSIX/filesystem self-check ------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// stat/dir/mmap/dlopen (libc-min src/posix.c) + std::filesystem ON
// (POSIX path over that layer).  See design/posix.md.
//
// Self-checks, verdict written to \Storage Card\RESULT-POSIX.TXT.
// Work happens under \Storage Card\POSIXTEST\ (created fresh; a
// previous run's leftovers are removed first):
//
//   * mkdir/stat/fstat/lstat, file size/mode/times, chmod read-only
//   * opendir/readdir/closedir + rewinddir, openat/unlinkat, dir fd
//   * truncate/ftruncate/fsync, rename-replace, remove file+dir
//   * mmap anonymous + MAP_SHARED file writeback on munmap,
//     MAP_PRIVATE no writeback, mprotect/msync/munmap partial
//   * dlopen failure path + dlerror, dlopen("coredll.dll"),
//     dlsym("#496") ordinal Sleep call, dlsym("Sleep") by name
//     (informational: named exports may not resolve on device)
//   * std::filesystem create_directory/directory_iterator/file_size/
//     rename/remove/current_path/canonical/space
//
// The last line is authoritative:
//   POSIX DONE pass=<0|1> fail_mask=0x<hex>
// A missing file or missing DONE line is a failure (hang included).
//
//===----------------------------------------------------------------------===//

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <filesystem>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;

/* Diagnostic only: the raw Win32 code behind a libc errno, so a
 * failure line shows both (errno=EIO alone hid the device code in
 * posix-run9).  GetLastError is coredll @516 in coredll.def. */
extern "C" __declspec(dllimport) unsigned GetLastError();

static const char result_path[] = "\\Storage Card\\RESULT-POSIX.TXT";
static const char work_dir[] = "/Storage Card/POSIXTEST";

enum {
  CHK_STAT = 1u << 0,
  CHK_DIR = 1u << 1,
  CHK_TRUNCATE = 1u << 2,
  CHK_RENAME_REMOVE = 1u << 3,
  CHK_MMAP_ANON = 1u << 4,
  CHK_MMAP_FILE = 1u << 5,
  CHK_DLOPEN = 1u << 6,
  CHK_FILESYSTEM = 1u << 7,
  CHK_CWD = 1u << 8,
};

static FILE *out;
static unsigned fail_mask;

static void check(unsigned bit, const char *name, bool ok) {
  std::fprintf(out, "POSIX %s %s errno=%d\n", name, ok ? "ok" : "FAIL",
               errno);
  std::fflush(out);
  if (!ok)
    fail_mask |= bit;
}

static bool write_file(const char *path, const char *data) {
  int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0)
    return false;
  size_t len = std::strlen(data);
  bool ok = write(fd, data, len) == (ssize_t)len && fsync(fd) == 0;
  return close(fd) == 0 && ok;
}

static std::string read_file(const char *path) {
  int fd = open(path, O_RDONLY);
  if (fd < 0)
    return {};
  char buf[256];
  ssize_t n = read(fd, buf, sizeof(buf) - 1);
  close(fd);
  if (n < 0)
    return {};
  buf[n] = '\0';
  return buf;
}

int main() {
  out = std::fopen(result_path, "w");
  if (out == nullptr)
    return 1;

  /* Fresh work directory (remove leftovers from a previous run). */
  std::error_code ec;
  fs::remove_all(work_dir, ec);
  bool setup = mkdir(work_dir, 0755) == 0;
  check(CHK_STAT, "mkdir-workdir", setup);
  if (!setup) {
    std::fprintf(out, "POSIX DONE pass=0 fail_mask=0x%x\n", fail_mask);
    std::fclose(out);
    return 1;
  }

  std::string file_a = std::string(work_dir) + "/a.txt";
  std::string file_b = std::string(work_dir) + "/b.txt";
  std::string sub_dir = std::string(work_dir) + "/sub";

  /* --- stat family --- */
  bool ok = write_file(file_a.c_str(), "hello posix\n"); /* 12 bytes */
  struct stat st {};
  ok = ok && stat(file_a.c_str(), &st) == 0 && S_ISREG(st.st_mode) &&
       st.st_size == 12 && st.st_mtim.tv_sec > 0;
  struct stat lst {};
  ok = ok && lstat(file_a.c_str(), &lst) == 0 && lst.st_size == 12;
  int fd = open(file_a.c_str(), O_RDONLY);
  struct stat fst {};
  ok = ok && fd >= 0 && fstat(fd, &fst) == 0 && fst.st_size == 12;
  if (fd >= 0)
    close(fd);
  ok = ok && mkdir(sub_dir.c_str(), 0755) == 0 &&
       stat(sub_dir.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
  ok = ok && stat("/Storage Card/POSIXTEST/nope.txt", &st) != 0 &&
       errno == ENOENT;
  /* chmod read-only toggle (the one permission bit there is). */
  ok = ok && chmod(file_a.c_str(), 0444) == 0 &&
       stat(file_a.c_str(), &st) == 0 && (st.st_mode & 0222) == 0 &&
       access(file_a.c_str(), W_OK) != 0 && chmod(file_a.c_str(), 0644) == 0;
  check(CHK_STAT, "stat", ok);

  /* --- directory enumeration + dir fd --- */
  ok = write_file((sub_dir + "/inner.txt").c_str(), "inner");
  errno = 0;
  DIR *dir = opendir(work_dir);
  std::fprintf(out, "POSIX dir-detail opendir=%p errno=%d win32=%u\n",
               (void *)dir, errno, GetLastError());
  int seen_a = 0, seen_sub = 0, seen_dot = 0;
  if (dir != nullptr) {
    while (struct dirent *e = readdir(dir)) {
      std::fprintf(out, "POSIX dir-entry name=%s type=%d\n", e->d_name,
                   (int)e->d_type);
      if (std::strcmp(e->d_name, "a.txt") == 0 && e->d_type == DT_REG)
        seen_a++;
      if (std::strcmp(e->d_name, "sub") == 0 && e->d_type == DT_DIR)
        seen_sub++;
      if (std::strcmp(e->d_name, ".") == 0 ||
          std::strcmp(e->d_name, "..") == 0)
        seen_dot++;
    }
    rewinddir(dir);
    int again = 0;
    while (readdir(dir) != nullptr)
      again++;
    ok = ok && again >= 2 && dirfd(dir) >= 0;
    ok = ok && closedir(dir) == 0;
  } else {
    ok = false;
  }
  ok = ok && seen_a == 1 && seen_sub == 1 && seen_dot == 0;
  errno = 0;
  int dfd = open(work_dir, O_RDONLY | O_DIRECTORY);
  std::fprintf(out,
               "POSIX dir-detail seen_a=%d seen_sub=%d seen_dot=%d "
               "dfd=%d errno=%d win32=%u\n",
               seen_a, seen_sub, seen_dot, dfd, errno, GetLastError());
  ok = ok && dfd >= 0;
  if (dfd >= 0) {
    errno = 0;
    int inner = openat(dfd, "sub/inner.txt", O_RDONLY);
    std::fprintf(out, "POSIX dir-detail openat=%d errno=%d win32=%u\n",
                 inner, errno, GetLastError());
    ok = ok && inner >= 0;
    if (inner >= 0)
      close(inner);
    struct stat dst {};
    errno = 0;
    int fst_rc = fstat(dfd, &dst);
    char buf[4];
    errno = 0;
    ssize_t read_rc = read(dfd, buf, sizeof(buf));
    int read_errno = errno;
    std::fprintf(out,
                 "POSIX dir-detail fstat=%d isdir=%d read=%d "
                 "read_errno=%d\n",
                 fst_rc, S_ISDIR(dst.st_mode) ? 1 : 0, (int)read_rc,
                 read_errno);
    ok = ok && fst_rc == 0 && S_ISDIR(dst.st_mode);
    ok = ok && read_rc < 0 && read_errno == EISDIR;
    close(dfd);
  }
  check(CHK_DIR, "dir", ok);

  /* --- truncate/ftruncate/fsync --- */
  ok = truncate(file_a.c_str(), 5) == 0 &&
       stat(file_a.c_str(), &st) == 0 && st.st_size == 5 &&
       read_file(file_a.c_str()) == "hello";
  fd = open(file_a.c_str(), O_RDWR);
  ok = ok && fd >= 0 && ftruncate(fd, 12) == 0 && fsync(fd) == 0 &&
       fstat(fd, &fst) == 0 && fst.st_size == 12;
  if (fd >= 0)
    close(fd);
  check(CHK_TRUNCATE, "truncate", ok);

  /* --- rename replaces, remove file and directory ---
   * Every step runs and reports rc/errno/raw Win32 code: the
   * posix-run9 failure (errno=5) could not be attributed to a step
   * because the old short-circuit chain hid which call failed. */
  {
    auto step = [](const char *name, int rc) {
      std::fprintf(out, "POSIX rename-detail %s rc=%d errno=%d win32=%u\n",
                   name, rc, errno, GetLastError());
      return rc == 0;
    };
    ok = write_file(file_b.c_str(), "old-b") &&
         write_file(file_a.c_str(), "new-a-content");
    errno = 0;
    ok = step("rename-replace", rename(file_a.c_str(), file_b.c_str())) &&
         ok;
    std::string after = read_file(file_b.c_str());
    std::fprintf(out, "POSIX rename-detail b-content=%s\n",
                 after.c_str());
    ok = ok && after == "new-a-content" &&
         access(file_a.c_str(), F_OK) != 0;
    errno = 0;
    ok = step("remove-b", remove(file_b.c_str())) && ok;
    errno = 0;
    ok = step("remove-inner",
              remove((sub_dir + "/inner.txt").c_str())) &&
         ok;
    errno = 0;
    ok = step("remove-subdir", remove(sub_dir.c_str())) && ok;
    ok = ok && access(sub_dir.c_str(), F_OK) != 0;

    /* Diagnostics for the posix-run10 sharing violation (remove-b
     * and fs remove of two.txt, both rename destinations, failed
     * with win32=32 although every handle was closed; the
     * never-renamed inner.txt removed fine).  Detail-only, not part
     * of ok.  FILE_SHARE_DELETE turned out to be rejected by CE
     * CreateFileW outright (artifact12/13: every fopen failed), so
     * libc now emulates POSIX unlink in file.c: sharing-violation
     * backoff, then rename-to-trash with deferred deletion.
     *   probe-renamed: rename, then remove with no intervening
     *     open/stat -- rc=0 now means the backoff or the trash
     *     path absorbed the FSD-busy destination.
     *   probe-open: remove while our own fd is open -- rc=0 means
     *     the rename-to-trash emulation worked (name gone, fd
     *     still open, deleted on close). */
    std::string file_c = std::string(work_dir) + "/c.txt";
    std::string file_d = std::string(work_dir) + "/d.txt";
    if (write_file(file_c.c_str(), "probe") &&
        rename(file_c.c_str(), file_d.c_str()) == 0) {
      errno = 0;
      step("probe-renamed-remove", remove(file_d.c_str()));
      remove(file_d.c_str()); /* best-effort cleanup */
    }
    std::string file_e = std::string(work_dir) + "/e.txt";
    if (write_file(file_e.c_str(), "probe")) {
      int efd = open(file_e.c_str(), O_RDONLY);
      errno = 0;
      step("probe-open-remove", remove(file_e.c_str()));
      if (efd >= 0)
        close(efd);
      remove(file_e.c_str()); /* best-effort cleanup */
    }
  }
  check(CHK_RENAME_REMOVE, "rename-remove", ok);

  /* --- mmap anonymous --- */
  void *anon = mmap(nullptr, 8192, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  ok = anon != MAP_FAILED;
  if (ok) {
    char *p = static_cast<char *>(anon);
    p[0] = 'x';
    p[8191] = 'y';
    ok = p[0] == 'x' && p[8191] == 'y' &&
         mprotect(anon, 4096, PROT_READ) == 0 && p[0] == 'x' &&
         munmap(anon, 4096) == 0 && /* partial unmap */
         p[4096] == 0 && munmap(p + 4096, 4096) == 0;
  }
  check(CHK_MMAP_ANON, "mmap-anon", ok);

  /* --- mmap file: MAP_SHARED writeback, MAP_PRIVATE none --- */
  std::string mmap_file = std::string(work_dir) + "/mmap.bin";
  ok = write_file(mmap_file.c_str(), "0123456789abcdef");
  fd = open(mmap_file.c_str(), O_RDWR);
  void *shared = fd >= 0 ? mmap(nullptr, 16, PROT_READ | PROT_WRITE,
                                MAP_SHARED, fd, 0)
                         : MAP_FAILED;
  ok = ok && shared != MAP_FAILED;
  if (shared != MAP_FAILED) {
    std::memcpy(shared, "SHARED!", 7);
    ok = ok && msync(shared, 16, MS_SYNC) == 0 && munmap(shared, 16) == 0;
  }
  if (fd >= 0)
    close(fd);
  ok = ok && read_file(mmap_file.c_str()) == "SHARED!789abcdef";
  fd = open(mmap_file.c_str(), O_RDWR);
  void *priv = fd >= 0 ? mmap(nullptr, 16, PROT_READ | PROT_WRITE,
                              MAP_PRIVATE, fd, 0)
                       : MAP_FAILED;
  ok = ok && priv != MAP_FAILED;
  if (priv != MAP_FAILED) {
    std::memcpy(priv, "PRIVATE", 7);
    ok = ok && munmap(priv, 16) == 0;
  }
  if (fd >= 0)
    close(fd);
  ok = ok && read_file(mmap_file.c_str()) == "SHARED!789abcdef";
  check(CHK_MMAP_FILE, "mmap-file", ok);

  /* --- dlopen/dlsym --- */
  ok = dlopen("no-such-module-xyz.dll", RTLD_NOW) == nullptr &&
       dlerror() != nullptr && dlerror() == nullptr;
  void *core = dlopen("coredll.dll", RTLD_NOW);
  ok = ok && core != nullptr;
  if (core != nullptr) {
    /* Ordinal form: Sleep is coredll @496. */
    using SleepFn = void (*)(unsigned);
    auto sleep_fn = reinterpret_cast<SleepFn>(dlsym(core, "#496"));
    ok = ok && sleep_fn != nullptr;
    if (sleep_fn != nullptr)
      sleep_fn(1);
    /* Named form is informational only: whether the device loader
     * resolves named coredll exports is part of what this measures. */
    void *named = dlsym(core, "Sleep");
    std::fprintf(out, "POSIX dlsym-name Sleep %s\n",
                 named != nullptr ? "ok" : "unresolved");
    ok = ok && dlclose(core) == 0;
  }
  check(CHK_DLOPEN, "dlopen", ok);

  /* --- std::filesystem --- */
  ok = true;
  try {
    fs::path root(work_dir);
    fs::path made = root / "fsdir";
    bool created = fs::create_directory(made);
    bool made_is_dir = fs::is_directory(made);
    std::fprintf(out, "POSIX fs-detail created=%d is_dir=%d\n",
                 created ? 1 : 0, made_is_dir ? 1 : 0);
    ok = ok && created && made_is_dir;
    fs::path f1 = made / "one.txt";
    ok = ok && write_file(f1.string().c_str(), "filesystem!");
    std::fprintf(out,
                 "POSIX fs-detail file_size=%llu exists=%d is_reg=%d\n",
                 (unsigned long long)fs::file_size(f1),
                 fs::exists(f1) ? 1 : 0,
                 fs::is_regular_file(f1) ? 1 : 0);
    ok = ok && fs::file_size(f1) == 11 && fs::exists(f1) &&
         fs::is_regular_file(f1);
    int entries = 0;
    for (const auto &entry : fs::directory_iterator(made)) {
      entries++;
      std::fprintf(out, "POSIX fs-entry name=%s\n",
                   entry.path().filename().string().c_str());
      ok = ok && entry.path().filename() == "one.txt";
    }
    ok = ok && entries == 1;
    fs::path f2 = made / "two.txt";
    fs::rename(f1, f2);
    ok = ok && fs::exists(f2) && !fs::exists(f1);
    bool removed_f2 = fs::remove(f2);
    bool removed_made = fs::remove(made);
    std::fprintf(out, "POSIX fs-detail entries=%d remove_f2=%d "
                      "remove_made=%d\n",
                 entries, removed_f2 ? 1 : 0, removed_made ? 1 : 0);
    ok = ok && removed_f2 && removed_made;
    fs::path canon = fs::canonical(root);
    ok = ok && canon.is_absolute() && fs::exists(canon);
    fs::space_info space = fs::space(root);
    ok = ok && space.capacity > 0 && space.available <= space.capacity;
    std::fprintf(out, "POSIX fs canonical=%s capacity=%llu\n",
                 canon.string().c_str(),
                 (unsigned long long)space.capacity);
  } catch (const std::exception &e) {
    std::fprintf(out, "POSIX filesystem exception: %s\n", e.what());
    ok = false;
  }
  check(CHK_FILESYSTEM, "filesystem", ok);

  /* --- cwd: '/'-separated, current_path agrees --- */
  ok = chdir(work_dir) == 0;
  char cwd_buf[512];
  ok = ok && getcwd(cwd_buf, sizeof(cwd_buf)) != nullptr &&
       std::strcmp(cwd_buf, work_dir) == 0;
  try {
    ok = ok && fs::current_path().string() == work_dir;
    ok = ok && chdir("..") == 0 &&
         fs::current_path().string() == "/Storage Card";
  } catch (const std::exception &e) {
    std::fprintf(out, "POSIX cwd exception: %s\n", e.what());
    ok = false;
  }
  check(CHK_CWD, "cwd", ok);

  std::fprintf(out, "POSIX DONE pass=%d fail_mask=0x%x\n",
               fail_mask == 0 ? 1 : 0, fail_mask);
  std::fclose(out);
  return fail_mask == 0 ? 0 : 1;
}
