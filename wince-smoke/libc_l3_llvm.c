/*===-- libc_l3_llvm.c - LLVM libc stage L3 check ---------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 *===----------------------------------------------------------------------===//
 *
 * Migration stage L3 self-check (design/libc-migration.md):
 * POSIX/file surface over the completed fd table -- open/read/
 * write/lseek/pread/pwrite/readv/writev, stat family, mkdir/
 * rmdir/chmod/access, dup/dup2/fcntl, record locks and flock,
 * directory snapshot (opendir/readdir/rewinddir/dirfd/fdopendir),
 * trash unlink (unlink/remove/rename/tmpfile of open files),
 * truncate/fsync/utimensat, realpath, statvfs, pathconf/sysconf,
 * cwd (getcwd/chdir/fchdir), mmap, dlopen/dlsym, ioctl, wait,
 * mkstemp, getentropy.  Linked against LLVM libc + libm only
 * (build-libc-l3-llvm.sh); libc-min is not linked.
 *
 * The result file \Storage Card\RESULT-LIBC-L3-LLVM.TXT ends with
 *   LIBC-L3-LLVM DONE pass=<0|1> fail_mask=0x<hex>
 * written by the first-registered atexit handler.
 *
 * Deliberately not asserted (stage limits, see design record):
 * socket fds (L5), pthread (L4), cross-process locks.
 * link/symlink are marker-emulated (no FS links) and asserted as
 * success with content/readlink round-trips in check_misc.
 *===----------------------------------------------------------------------===*/

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static const char result_path[] = "\\Storage Card\\RESULT-LIBC-L3-LLVM.TXT";
static const char dir_path[] = "\\Storage Card\\LIBC-L3-DIR";
static const char file_a[] = "\\Storage Card\\LIBC-L3-DIR\\a.txt";
static const char file_b[] = "\\Storage Card\\LIBC-L3-DIR\\b.txt";
static const char file_c[] = "\\Storage Card\\LIBC-L3-DIR\\c.txt";

enum {
  CHK_OPEN_IO = 1u << 0,
  CHK_STAT = 1u << 1,
  CHK_DIR = 1u << 2,
  CHK_DUP_FCNTL = 1u << 3,
  CHK_LOCKS = 1u << 4,
  CHK_TRASH = 1u << 5,
  CHK_CWD = 1u << 6,
  CHK_TRUNC_SYNC_TIME = 1u << 7,
  CHK_MISC = 1u << 8,
  CHK_MMAP = 1u << 9,
  CHK_DLOPEN = 1u << 10,
  CHK_TMP = 1u << 11,
};

static unsigned fail_mask;

static int append_line(const char *line) {
  FILE *f = fopen(result_path, "a");
  if (f == NULL)
    return -1;
  int rc = fputs(line, f);
  if (fclose(f) != 0)
    rc = EOF;
  return rc == EOF ? -1 : 0;
}


/* Stage line per check so a QEMU hang/fail localises to one check
 * (the DONE line alone did not, artifact25). */
static void stage_line(const char *name) {
  char line[96];
  snprintf(line, sizeof(line), "LIBC-L3-LLVM stage %s fail_mask=0x%x\n", name,
           fail_mask);
  append_line(line);
}

static void atexit_trailer(void) {
  char line[64];
  snprintf(line, sizeof(line), "LIBC-L3-LLVM DONE pass=%d fail_mask=0x%x\n",
           fail_mask == 0 ? 1 : 0, fail_mask);
  append_line(line);
}

static int write_all(int fd, const char *s) {
  size_t len = strlen(s);
  return write(fd, s, len) == (ssize_t)len ? 0 : -1;
}

static void check_open_io(void) {
  int fd = open(file_a, O_RDWR | O_CREAT | O_TRUNC, 0644);
  if (fd < 0 || write_all(fd, "hello-posix") != 0)
    goto fail;
  if (lseek(fd, 0, SEEK_SET) != 0)
    goto fail;
  char buf[32] = {0};
  if (read(fd, buf, 5) != 5 || memcmp(buf, "hello", 5) != 0)
    goto fail;
  /* pread does not move the offset; pwrite likewise. */
  if (pread(fd, buf, 5, 6) != 5 || memcmp(buf, "posix", 5) != 0)
    goto fail;
  if (lseek(fd, 0, SEEK_CUR) != 5)
    goto fail;
  if (pwrite(fd, "POSIX", 5, 6) != 5)
    goto fail;
  /* readv/writev */
  struct iovec iov[2] = {{buf, 5}, {buf + 8, 5}};
  /* Bytes 0..9 are "hello-POSI": the second iovec starts at the
   * '-' separator, not at "POSIX" (measured on device; the old
   * expectation failed check_open_io and cascaded into stat/dir/
   * dup/trash). */
  if (preadv(fd, iov, 2, 0) != 10 || memcmp(buf, "hello", 5) != 0 ||
      memcmp(buf + 8, "-POSI", 5) != 0)
    goto fail;
  if (lseek(fd, 0, SEEK_END) != 11)
    goto fail;
  const char *parts[2] = {"!", "?"};
  struct iovec wiov[2] = {{(void *)parts[0], 1}, {(void *)parts[1], 1}};
  if (writev(fd, wiov, 2) != 2)
    goto fail;
  /* O_APPEND + O_EXCL + creat + openat via dir fd */
  int dfd = open(dir_path, O_RDONLY | O_DIRECTORY);
  if (dfd < 0)
    goto fail;
  int afd = openat(dfd, "a.txt", O_RDONLY);
  if (afd < 0 || pread(afd, buf, 13, 0) != 13 ||
      memcmp(buf, "hello-POSIX!?", 13) != 0)
    goto fail;
  close(afd);
  close(dfd);
  errno = 0;
  if (open(file_a, O_RDWR | O_CREAT | O_EXCL, 0644) >= 0 || errno != EEXIST)
    goto fail;
  int cfd = creat(file_b, 0644);
  if (cfd < 0 || write_all(cfd, "b") != 0 || close(cfd) != 0)
    goto fail;
  if (close(fd) != 0)
    goto fail;
  /* read on write-only / bad fd */
  fd = open(file_a, O_WRONLY);
  if (fd < 0 || read(fd, buf, 1) != -1 || errno != EBADF)
    goto fail;
  close(fd);
  if (close(999) != -1 || errno != EBADF)
    goto fail;
  return;
fail:
  fail_mask |= CHK_OPEN_IO;
}

static void check_stat(void) {
  struct stat st;
  if (stat(file_a, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size != 13)
    goto fail;
  if (lstat(file_a, &st) != 0 || st.st_nlink < 1)
    goto fail;
  if (stat(dir_path, &st) != 0 || !S_ISDIR(st.st_mode))
    goto fail;
  int fd = open(file_a, O_RDONLY);
  if (fd < 0 || fstat(fd, &st) != 0 || st.st_size != 13)
    goto fail;
  close(fd);
  int dfd = open(dir_path, O_RDONLY | O_DIRECTORY);
  if (dfd < 0 || fstatat(dfd, "a.txt", &st, 0) != 0 || st.st_size != 13)
    goto fail;
  close(dfd);
  if (access(file_a, F_OK | R_OK) != 0 || access(file_c, F_OK) == 0)
    goto fail;
  /* chmod toggles the read-only attribute only. */
  if (chmod(file_b, 0444) != 0 || stat(file_b, &st) != 0 ||
      (st.st_mode & 0222) != 0 || access(file_b, W_OK) == 0)
    goto fail;
  if (chmod(file_b, 0644) != 0 || access(file_b, W_OK) != 0)
    goto fail;
  fd = open(file_b, O_RDONLY);
  if (fd < 0 || fchmod(fd, 0444) != 0 || fchmod(fd, 0644) != 0)
    goto fail;
  close(fd);
  if (umask(022) != 022)
    goto fail;
  return;
fail:
  fail_mask |= CHK_STAT;
}

static void check_dir(void) {
  DIR *dir = opendir(dir_path);
  if (dir == NULL || dirfd(dir) < 0)
    goto fail;
  int seen_a = 0, seen_b = 0;
  struct dirent *ent;
  while ((ent = readdir(dir)) != NULL) {
    if (strcmp(ent->d_name, "a.txt") == 0) {
      seen_a = 1;
      if (ent->d_type != DT_REG)
        goto fail;
    }
    if (strcmp(ent->d_name, "b.txt") == 0)
      seen_b = 1;
    if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
      goto fail;
  }
  if (!seen_a || !seen_b)
    goto fail;
  rewinddir(dir);
  if (readdir(dir) == NULL)
    goto fail;
  if (closedir(dir) != 0)
    goto fail;
  int dfd = open(dir_path, O_RDONLY | O_DIRECTORY);
  if (dfd < 0)
    goto fail;
  dir = fdopendir(dfd);
  if (dir == NULL || readdir(dir) == NULL || closedir(dir) != 0)
    goto fail;
  /* mkdir/rmdir + mkdirat */
  if (mkdir("\\Storage Card\\LIBC-L3-DIR\\sub", 0755) != 0)
    goto fail;
  dfd = open(dir_path, O_RDONLY | O_DIRECTORY);
  if (dfd < 0 || mkdirat(dfd, "sub2", 0755) != 0)
    goto fail;
  close(dfd);
  if (rmdir("\\Storage Card\\LIBC-L3-DIR\\sub") != 0 ||
      rmdir("\\Storage Card\\LIBC-L3-DIR\\sub2") != 0)
    goto fail;
  if (rmdir(file_a) == 0 || errno != ENOTDIR)
    goto fail;
  return;
fail:
  fail_mask |= CHK_DIR;
}

static void check_dup_fcntl(void) {
  int fd = open(file_a, O_RDWR);
  if (fd < 0)
    goto fail;
  int dupfd = dup(fd);
  if (dupfd < 0 || dupfd == fd)
    goto fail;
  /* Shared offset across dup. */
  if (lseek(fd, 6, SEEK_SET) != 6)
    goto fail;
  char buf[8] = {0};
  if (read(dupfd, buf, 5) != 5 || memcmp(buf, "POSIX", 5) != 0)
    goto fail;
  if (lseek(fd, 0, SEEK_CUR) != 11)
    goto fail;
  int flags = fcntl(fd, F_GETFL);
  if (flags < 0 || (flags & O_ACCMODE) != O_RDWR)
    goto fail;
  if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0 ||
      (fcntl(dupfd, F_GETFL) & O_NONBLOCK) == 0)
    goto fail;
  if (fcntl(fd, F_SETFL, flags) != 0)
    goto fail;
  if (fcntl(fd, F_GETFD) != 0 || fcntl(fd, F_SETFD, FD_CLOEXEC) != 0)
    goto fail;
  int dupfd2 = fcntl(fd, F_DUPFD, 100);
  if (dupfd2 < 100)
    goto fail;
  close(dupfd2);
  /* dup2 onto an occupied slot closes it first. */
  int other = open(file_b, O_RDONLY);
  if (other < 0 || dup2(fd, other) != other)
    goto fail;
  if (lseek(other, 0, SEEK_SET) != 0 || read(other, buf, 5) != 5 ||
      memcmp(buf, "hello", 5) != 0)
    goto fail;
  close(other);
  close(dupfd);
  /* Last close releases; the original is still usable until now. */
  if (close(fd) != 0)
    goto fail;
  if (isatty(1) != 0)
    goto fail;
  return;
fail:
  fail_mask |= CHK_DUP_FCNTL;
}

static void check_locks(void) {
  int fd1 = open(file_a, O_RDWR);
  int fd2 = open(file_a, O_RDWR);
  if (fd1 < 0 || fd2 < 0)
    goto fail;
  struct flock fl = {0};
  fl.l_type = F_WRLCK;
  fl.l_whence = SEEK_SET;
  fl.l_start = 0;
  fl.l_len = 0;
  if (fcntl(fd1, F_SETLK, &fl) != 0)
    goto fail;
  struct flock query = fl;
  if (fcntl(fd2, F_GETLK, &query) != 0 || query.l_type != F_UNLCK)
    goto fail; /* POSIX self-semantics */
  fl.l_type = F_UNLCK;
  if (fcntl(fd1, F_SETLK, &fl) != 0)
    goto fail;
  /* flock: separate descriptions conflict. */
  if (flock(fd1, LOCK_EX | LOCK_NB) != 0)
    goto fail;
  errno = 0;
  if (flock(fd2, LOCK_EX | LOCK_NB) == 0 || errno != EWOULDBLOCK)
    goto fail;
  int dupfd = dup(fd1);
  if (dupfd < 0 || flock(dupfd, LOCK_EX | LOCK_NB) != 0)
    goto fail; /* dup shares the description lock */
  close(dupfd);
  if (flock(fd1, LOCK_UN) != 0 || flock(fd2, LOCK_SH | LOCK_NB) != 0)
    goto fail;
  close(fd1);
  close(fd2);
  return;
fail:
  fail_mask |= CHK_LOCKS;
}

static void check_trash(void) {
  /* unlink of an open file: name gone at once, fd stays usable. */
  int fd = open(file_c, O_RDWR | O_CREAT | O_TRUNC, 0644);
  if (fd < 0 || write_all(fd, "trash-me") != 0)
    goto fail;
  if (unlink(file_c) != 0 || access(file_c, F_OK) == 0)
    goto fail;
  char buf[16] = {0};
  if (pread(fd, buf, 8, 0) != 8 || memcmp(buf, "trash-me", 8) != 0)
    goto fail;
  if (close(fd) != 0)
    goto fail;
  /* remove() of an open file, and of an empty directory. */
  fd = open(file_c, O_RDWR | O_CREAT | O_TRUNC, 0644);
  if (fd < 0 || remove(file_c) != 0 || access(file_c, F_OK) == 0)
    goto fail;
  close(fd);
  if (mkdir(file_c, 0755) != 0 || remove(file_c) != 0)
    goto fail;
  /* rename over an open destination: its fd keeps old contents. */
  int src = open(file_c, O_RDWR | O_CREAT | O_TRUNC, 0644);
  if (src < 0 || write_all(src, "new") != 0 || close(src) != 0)
    goto fail;
  int dst = open(file_b, O_RDWR);
  if (dst < 0 || rename(file_c, file_b) != 0)
    goto fail;
  memset(buf, 0, sizeof(buf));
  if (pread(dst, buf, 1, 0) != 1 || buf[0] != 'b')
    goto fail;
  close(dst);
  memset(buf, 0, sizeof(buf));
  int check = open(file_b, O_RDONLY);
  if (check < 0 || read(check, buf, 3) != 3 || memcmp(buf, "new", 3) != 0)
    goto fail;
  close(check);
  /* rename onto itself succeeds and keeps the file. */
  if (rename(file_b, file_b) != 0 || access(file_b, F_OK) != 0)
    goto fail;
  /* renameat + unlinkat */
  int dfd = open(dir_path, O_RDONLY | O_DIRECTORY);
  if (dfd < 0 || renameat(dfd, "b.txt", dfd, "c.txt") != 0 ||
      access(file_c, F_OK) != 0 || unlinkat(dfd, "c.txt", 0) != 0)
    goto fail;
  close(dfd);
  /* tmpfile: name unlinked at once, stream usable. */
  FILE *tmp = tmpfile();
  if (tmp == NULL || fputs("tmpdata", tmp) == EOF || fflush(tmp) != 0)
    goto fail;
  if (fseek(tmp, 0, SEEK_SET) != 0 || fgets(buf, sizeof(buf), tmp) == NULL ||
      strcmp(buf, "tmpdata") != 0)
    goto fail;
  if (fclose(tmp) != 0)
    goto fail;
  return;
fail:
  fail_mask |= CHK_TRASH;
}

static void check_cwd(void) {
  char cwd[PATH_MAX];
  if (getcwd(cwd, sizeof(cwd)) == NULL || cwd[0] != '/')
    goto fail;
  char saved[PATH_MAX];
  strcpy(saved, cwd);
  if (chdir(dir_path) != 0 || getcwd(cwd, sizeof(cwd)) == NULL ||
      strstr(cwd, "LIBC-L3-DIR") == NULL)
    goto fail;
  /* Relative open joins the emulated cwd. */
  int fd = open("a.txt", O_RDONLY);
  if (fd < 0)
    goto fail;
  close(fd);
  if (chdir("..") != 0)
    goto fail;
  int dfd = open(dir_path, O_RDONLY | O_DIRECTORY);
  if (dfd < 0 || fchdir(dfd) != 0)
    goto fail;
  close(dfd);
  if (chdir(saved) != 0)
    goto fail;
  errno = 0;
  if (chdir("\\Storage Card\\LIBC-L3-NOPE") == 0)
    goto fail;
  if (getcwd(cwd, 2) != NULL || errno != ERANGE)
    goto fail;
  char *alloc = getcwd(NULL, 0);
  if (alloc == NULL)
    goto fail;
  free(alloc);
  return;
fail:
  fail_mask |= CHK_CWD;
}

static void check_trunc_sync_time(void) {
  stage_line("trunc-1");
  int fd = open(file_b, O_RDWR | O_CREAT | O_TRUNC, 0644);
  stage_line("trunc-2");
  if (fd < 0 || write_all(fd, "0123456789") != 0)
    goto fail;
  stage_line("trunc-3");
  if (ftruncate(fd, 4) != 0 || fsync(fd) != 0 || fdatasync(fd) != 0)
    goto fail;
  stage_line("trunc-4");
  struct stat st;
  stage_line("trunc-5");
  if (fstat(fd, &st) != 0 || st.st_size != 4)
    goto fail;
  stage_line("trunc-6");
  if (truncate(file_b, 8) != 0 || stat(file_b, &st) != 0 || st.st_size != 8)
    goto fail;
  stage_line("trunc-7");
  struct timespec times[2] = {{1700000000, 0}, {1700000000, 500000000}};
  stage_line("trunc-8");
  if (futimens(fd, times) != 0 || fstat(fd, &st) != 0 ||
      st.st_mtime != 1700000000)
    goto fail;
  stage_line("trunc-9");
  close(fd);
  stage_line("trunc-10");
  if (utimensat(AT_FDCWD, file_b, times, 0) != 0)
    goto fail;
  stage_line("trunc-11");
  struct timeval tv[2] = {{1700000100, 0}, {1700000100, 0}};
  stage_line("trunc-12");
  if (utimes(file_b, tv) != 0 || stat(file_b, &st) != 0 ||
      st.st_mtime != 1700000100)
    goto fail;
  stage_line("trunc-13");
  fd = open(file_b, O_RDONLY);
  stage_line("trunc-14");
  if (fd < 0 || futimes(fd, tv) != 0)
    goto fail;
  stage_line("trunc-15");
  close(fd);
  return;
fail:
  fail_mask |= CHK_TRUNC_SYNC_TIME;
}

static void check_misc(void) {
  if (sysconf(_SC_OPEN_MAX) != 1024 || sysconf(_SC_PAGESIZE) != 4096 ||
      getpagesize() != 4096 || getdtablesize() != 1024)
    goto fail;
  if (pathconf(file_a, _PC_PATH_MAX) != PATH_MAX ||
      pathconf(file_a, _PC_NAME_MAX) != 255)
    goto fail;
  int fd = open(file_a, O_RDONLY);
  if (fd < 0 || fpathconf(fd, _PC_NAME_MAX) != 255)
    goto fail;
  struct statvfs vfs;
  if (statvfs(dir_path, &vfs) != 0 || vfs.f_blocks == 0 ||
      vfs.f_namemax != 255)
    goto fail;
  if (fstatvfs(fd, &vfs) != 0)
    goto fail;
  int avail = -1;
  if (ioctl(fd, FIONREAD, &avail) != 0 || avail != 13)
    goto fail;
  close(fd);
  char *resolved = realpath(file_a, NULL);
  if (resolved == NULL || strstr(resolved, "a.txt") == NULL)
    goto fail;
  free(resolved);
  char buf[PATH_MAX];
  if (realpath("\\Storage Card\\LIBC-L3-DIR\\..\\LIBC-L3-DIR\\a.txt", buf) ==
      NULL)
    goto fail;
  if (getpid() == 0 || getuid() != 0 || geteuid() != 0 || getgid() != 0)
    goto fail;
  /* Marker-emulated links: hard link reads through, symlink
   * readlink returns the stored target, plain file is EINVAL. */
  unlink(file_c);
  if (link(file_a, file_c) != 0)
    goto fail;
  {
    int lfd = open(file_c, O_RDONLY);
    char lbuf[16] = {0};
    int lok = lfd >= 0 && read(lfd, lbuf, sizeof(lbuf) - 1) > 0 &&
              strstr(lbuf, "hello") != NULL;
    if (lfd >= 0)
      close(lfd);
    if (!lok || unlink(file_c) != 0)
      goto fail;
  }
  if (symlink(file_a, file_c) != 0)
    goto fail;
  {
    ssize_t n = readlink(file_c, buf, sizeof(buf) - 1);
    if (n <= 0)
      goto fail;
    buf[n] = '\0';
    if (strstr(buf, "a.txt") == NULL || unlink(file_c) != 0)
      goto fail;
  }
  errno = 0;
  if (readlink(file_a, buf, sizeof(buf)) != -1 || errno != EINVAL)
    goto fail;
  int status = 0;
  errno = 0;
  if (waitpid(-1, &status, WNOHANG) != -1 || errno != ECHILD)
    goto fail;
  unsigned char entropy[16];
  if (getentropy(entropy, sizeof(entropy)) != 0)
    goto fail;
  return;
fail:
  fail_mask |= CHK_MISC;
}

static void check_mmap(void) {
  void *anon = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (anon == MAP_FAILED)
    goto fail;
  strcpy((char *)anon, "anon");
  if (strcmp((char *)anon, "anon") != 0 || munmap(anon, 4096) != 0)
    goto fail;
  int fd = open(file_b, O_RDWR);
  if (fd < 0)
    goto fail;
  char *map = mmap(NULL, 8, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (map == MAP_FAILED || memcmp(map, "0123", 4) != 0)
    goto fail;
  map[0] = 'X';
  if (msync(map, 8, MS_SYNC) != 0 || munmap(map, 8) != 0)
    goto fail;
  char buf[8] = {0};
  if (pread(fd, buf, 4, 0) != 4 || buf[0] != 'X')
    goto fail;
  close(fd);
  return;
fail:
  fail_mask |= CHK_MMAP;
}

static void check_dlopen(void) {
  void *handle = dlopen(NULL, RTLD_NOW);
  if (handle == NULL)
    goto fail;
  /* Ordinal form reaches coredll reliably on this device. */
  void *sym = dlsym(RTLD_DEFAULT, "#535"); /* GetTickCount */
  if (sym == NULL)
    goto fail;
  if (dlclose(handle) != 0)
    goto fail;
  if (dlopen("LIBC-L3-NOPE.dll", RTLD_NOW) != NULL || dlerror() == NULL)
    goto fail;
  return;
fail:
  fail_mask |= CHK_DLOPEN;
}

static void check_tmp(void) {
  char tmpl[] = "\\Storage Card\\LIBC-L3-DIR\\tmpXXXXXX";
  int fd = mkstemp(tmpl);
  if (fd < 0 || strstr(tmpl, "XXXXXX") != NULL || write_all(fd, "t") != 0)
    goto fail;
  close(fd);
  if (unlink(tmpl) != 0)
    goto fail;
  return;
fail:
  fail_mask |= CHK_TMP;
}

int main(void) {
  atexit(atexit_trailer);
  remove(result_path);
  /* Clean slate (ignore failures: first run has nothing). */
  unlink(file_a);
  unlink(file_b);
  unlink(file_c);
  rmdir(dir_path);
  if (mkdir(dir_path, 0755) != 0)
    fail_mask |= CHK_DIR;

  check_open_io();
  stage_line("check_open_io");
  check_stat();
  stage_line("check_stat");
  check_dir();
  stage_line("check_dir");
  check_dup_fcntl();
  stage_line("check_dup_fcntl");
  check_locks();
  stage_line("check_locks");
  check_trash();
  stage_line("check_trash");
  check_cwd();
  stage_line("check_cwd");
  check_trunc_sync_time();
  stage_line("check_trunc_sync_time");
  check_misc();
  stage_line("check_misc");
  check_mmap();
  stage_line("check_mmap");
  check_dlopen();
  stage_line("check_dlopen");
  check_tmp();
  stage_line("check_tmp");

  char line[96];
  snprintf(line, sizeof(line), "LIBC-L3-LLVM checks done fail_mask=0x%x\n",
           fail_mask);
  append_line(line);
  return fail_mask == 0 ? 0 : 1;
}
