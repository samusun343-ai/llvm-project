/* Host-only functional test for the Phase 2c POSIX layer (NOT built
 * for WinCE).  file.c + posix.c + stdio.c + errno.c + crt/utfconv.c
 * are compiled for the host with their public symbols renamed to
 * wince_*; host_posix_shim.c provides the WinCE primitives over the
 * host filesystem.  This exercises path resolution/normalisation,
 * stat/dir snapshot, truncate, rename-replace, remove, mmap
 * writeback and dlopen logic for real; it does not prove device
 * behaviour (FIND_DATA layout, named exports, protection bits) --
 * that is posix_run.cpp's job under QEMU.
 *
 * Build and run from wince-sysroot/:
 *   RENAMES="-D__errno_location=wince___errno_location 
 *     -Daccess=wince_access -Dasprintf=wince_asprintf -Dchdir=wince_chdir 
 *     -Dchmod=wince_chmod -Dclearerr=wince_clearerr -Dclose=wince_close 
 *     -Dclosedir=wince_closedir -Dcreat=wince_creat -Ddirfd=wince_dirfd 
 *     -Ddlclose=wince_dlclose -Ddlerror=wince_dlerror 
 *     -Ddlopen=wince_dlopen -Ddlsym=wince_dlsym 
 *     -Dfaccessat=wince_faccessat -Dfchmod=wince_fchmod 
 *     -Dfchmodat=wince_fchmodat -Dfclose=wince_fclose 
 *     -Dfdatasync=wince_fdatasync -Dfdopen=wince_fdopen 
 *     -Dfdopendir=wince_fdopendir -Dfeof=wince_feof -Dferror=wince_ferror 
 *     -Dfflush=wince_fflush -Dfgetc=wince_fgetc -Dfgetpos=wince_fgetpos 
 *     -Dfgets=wince_fgets -Dfgetwc=wince_fgetwc -Dfgetws=wince_fgetws 
 *     -Dfileno=wince_fileno -Dfopen=wince_fopen 
 *     -Dfpathconf=wince_fpathconf -Dfprintf=wince_fprintf 
 *     -Dfputc=wince_fputc -Dfputs=wince_fputs -Dfputwc=wince_fputwc 
 *     -Dfputws=wince_fputws -Dfread=wince_fread -Dfreopen=wince_freopen 
 *     -Dfseek=wince_fseek -Dfseeko=wince_fseeko -Dfsetpos=wince_fsetpos 
 *     -Dfstat=wince_fstat -Dfstatat=wince_fstatat 
 *     -Dfstatvfs=wince_fstatvfs -Dfsync=wince_fsync -Dftell=wince_ftell 
 *     -Dftello=wince_ftello -Dftruncate=wince_ftruncate 
 *     -Dfutimens=wince_futimens -Dfwide=wince_fwide 
 *     -Dfwprintf=wince_fwprintf -Dfwrite=wince_fwrite -Dgetc=wince_getc 
 *     -Dgetchar=wince_getchar -Dgetcwd=wince_getcwd 
 *     -Dgetpagesize=wince_getpagesize -Dgetpid=wince_getpid 
 *     -Dgetwc=wince_getwc -Dgetwchar=wince_getwchar -Disatty=wince_isatty 
 *     -Dlink=wince_link -Dlseek=wince_lseek -Dlstat=wince_lstat 
 *     -Dmadvise=wince_madvise -Dmkdir=wince_mkdir -Dmkdirat=wince_mkdirat 
 *     -Dmmap=wince_mmap -Dmprotect=wince_mprotect -Dmsync=wince_msync 
 *     -Dmunmap=wince_munmap -Dgetdtablesize=wince_getdtablesize -Dopen=wince_open -Dopenat=wince_openat
 *     -Dpread=wince_pread -Dpwrite=wince_pwrite -Dpreadv=wince_preadv
 *     -Dpwritev=wince_pwritev -Dreadv=wince_readv -Dwritev=wince_writev 
 *     -Dopendir=wince_opendir -Dpathconf=wince_pathconf 
 *     -Dperror=wince_perror -Dprintf=wince_printf -Dputc=wince_putc 
 *     -Dputchar=wince_putchar -Dputs=wince_puts -Dputwc=wince_putwc 
 *     -Dputwchar=wince_putwchar -Dread=wince_read -Dreaddir=wince_readdir 
 *     -Dreadlink=wince_readlink -Drealpath=wince_realpath 
 *     -Dremove=wince_remove -Drename=wince_rename 
 *     -Drenameat=wince_renameat -Drewind=wince_rewind 
 *     -Drewinddir=wince_rewinddir -Drmdir=wince_rmdir 
 *     -Dsetbuf=wince_setbuf -Dsetvbuf=wince_setvbuf 
 *     -Dsnprintf=wince_snprintf -Dsprintf=wince_sprintf -Dstat=wince_stat 
 *     -Dstatvfs=wince_statvfs -Dstderr=wince_stderr -Dstdin=wince_stdin 
 *     -Dstdout=wince_stdout -Dswprintf=wince_swprintf 
 *     -Dsymlink=wince_symlink -Dsysconf=wince_sysconf 
 *     -Dtmpfile=wince_tmpfile -Dtmpnam=wince_tmpnam 
 *     -Dtruncate=wince_truncate -Dumask=wince_umask -Dungetc=wince_ungetc 
 *     -Dungetwc=wince_ungetwc -Dunlink=wince_unlink 
 *     -Dunlinkat=wince_unlinkat -Dutimensat=wince_utimensat 
 *     -Dutimes=wince_utimes -Dvasprintf=wince_vasprintf 
 *     -Dvfprintf=wince_vfprintf -Dvfwprintf=wince_vfwprintf 
 *     -Dvprintf=wince_vprintf -Dvsnprintf=wince_vsnprintf 
 *     -Dvsprintf=wince_vsprintf -Dvswprintf=wince_vswprintf 
 *     -Dvwprintf=wince_vwprintf -Dwprintf=wince_wprintf 
 *     -Dwrite=wince_write"
 *   for f in file posix stdio errno; do
 *     clang -std=c11 -Wall -Wextra $RENAMES -I libc-min/include \
 *       -I include -c libc-min/src/$f.c -o /tmp/host_$f.o; done
 *   clang -std=c11 -Wall -Wextra -c crt/utfconv.c -o /tmp/host_utfconv.o
 *   clang -std=c11 -Wall -Wextra \
 *     -c libc-min/tests/host_posix_shim.c -o /tmp/host_posix_shim.o
 *   clang -std=c11 -Wall -Wextra $RENAMES -I libc-min/include \
 *     -I include -c libc-min/tests/host_posix_test.c \
 *     -o /tmp/host_posix_test.o
 *   clang /tmp/host_file.o /tmp/host_posix.o /tmp/host_stdio.o \
 *     /tmp/host_errno.o /tmp/host_utfconv.o /tmp/host_posix_shim.o \
 *     /tmp/host_posix_test.o -o /tmp/host_posix_test
 *   /tmp/host_posix_test
 */

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <limits.h>
#include <sys/statvfs.h>
#include <sys/uio.h>
#include <unistd.h>

void __wince_fd_init(const char *module_path_utf8);
void host_posix_setup(void);
int host_posix_sleep_calls(void);

static int fails;
#define CHECK(c)                                                       \
  do {                                                                 \
    if (!(c)) {                                                        \
      printf("FAIL %s:%d %s errno=%d\n", __FILE__, __LINE__, #c,       \
             errno);                                                   \
      fails++;                                                         \
    }                                                                  \
  } while (0)

static int write_file(const char *path, const char *data) {
  int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0)
    return 0;
  size_t len = strlen(data);
  int ok = write(fd, data, len) == (ssize_t)len && fsync(fd) == 0;
  return close(fd) == 0 && ok;
}

static int file_equals(const char *path, const char *want) {
  int fd = open(path, O_RDONLY);
  if (fd < 0)
    return 0;
  char buf[256];
  ssize_t n = read(fd, buf, sizeof(buf) - 1);
  close(fd);
  if (n < 0)
    return 0;
  buf[n] = '\0';
  return strcmp(buf, want) == 0;
}

int main(void) {
  host_posix_setup();
  __wince_fd_init("\\Storage Card\\host_posix_test.exe");

  char cwd[512];
  CHECK(getcwd(cwd, sizeof(cwd)) != NULL &&
        strcmp(cwd, "/Storage Card") == 0);
  CHECK(mkdir("/Storage Card/POSIXTEST", 0755) == 0);
  CHECK(mkdir("/Storage Card/POSIXTEST", 0755) != 0 && errno == EEXIST);
  CHECK(chdir("POSIXTEST") == 0);
  CHECK(getcwd(cwd, sizeof(cwd)) != NULL &&
        strcmp(cwd, "/Storage Card/POSIXTEST") == 0);
  CHECK(chdir("./sub/../.") != 0); /* sub does not exist yet */
  CHECK(mkdir("sub", 0755) == 0);
  CHECK(chdir("sub/..") == 0 &&
        strcmp(getcwd(cwd, sizeof(cwd)), "/Storage Card/POSIXTEST") == 0);

  /* stat family */
  CHECK(write_file("a.txt", "hello posix\n"));
  struct stat st;
  CHECK(stat("a.txt", &st) == 0 && S_ISREG(st.st_mode) &&
        st.st_size == 12 && st.st_mtim.tv_sec > 0);
  CHECK(lstat("a.txt", &st) == 0 && st.st_size == 12);
  int fd = open("a.txt", O_RDONLY);
  CHECK(fd >= 0 && fstat(fd, &st) == 0 && st.st_size == 12);
  CHECK(close(fd) == 0);
  CHECK(stat("sub", &st) == 0 && S_ISDIR(st.st_mode));
  CHECK(stat("nope.txt", &st) != 0 && errno == ENOENT);
  CHECK(stat("/", &st) == 0 && S_ISDIR(st.st_mode));
  CHECK(chmod("a.txt", 0444) == 0 && stat("a.txt", &st) == 0 &&
        (st.st_mode & 0222) == 0 && access("a.txt", W_OK) != 0);
  CHECK(chmod("a.txt", 0644) == 0 && access("a.txt", W_OK) == 0);

  /* dir enumeration + dir fd */
  CHECK(write_file("sub/inner.txt", "inner"));
  DIR *dir = opendir(".");
  CHECK(dir != NULL);
  int seen_a = 0, seen_sub = 0, total = 0;
  struct dirent *e;
  while (dir != NULL && (e = readdir(dir)) != NULL) {
    total++;
    if (strcmp(e->d_name, "a.txt") == 0 && e->d_type == DT_REG)
      seen_a++;
    if (strcmp(e->d_name, "sub") == 0 && e->d_type == DT_DIR)
      seen_sub++;
  }
  CHECK(seen_a == 1 && seen_sub == 1 && total == 2);
  if (dir != NULL) {
    rewinddir(dir);
    int again = 0;
    while (readdir(dir) != NULL)
      again++;
    CHECK(again == 2 && dirfd(dir) >= 0);
    CHECK(closedir(dir) == 0);
  }
  DIR *empty = opendir("sub");
  CHECK(empty != NULL);
  if (empty != NULL) {
    CHECK(readdir(empty) != NULL); /* inner.txt */
    errno = 0;
    CHECK(readdir(empty) == NULL && errno == 0);
    closedir(empty);
  }
  int dfd = open(".", O_RDONLY | O_DIRECTORY);
  CHECK(dfd >= 0);
  if (dfd >= 0) {
    int inner = openat(dfd, "sub/inner.txt", O_RDONLY);
    CHECK(inner >= 0);
    if (inner >= 0)
      close(inner);
    CHECK(fstatat(dfd, "a.txt", &st, 0) == 0 && st.st_size == 12);
    char buf[4];
    CHECK(read(dfd, buf, sizeof(buf)) < 0 && errno == EISDIR);
    CHECK(close(dfd) == 0);
  }
  CHECK(open("a.txt", O_RDONLY | O_DIRECTORY) < 0 && errno == ENOTDIR);

  /* truncate */
  CHECK(truncate("a.txt", 5) == 0 && file_equals("a.txt", "hello"));
  fd = open("a.txt", O_RDWR);
  CHECK(fd >= 0 && ftruncate(fd, 12) == 0 && fstat(fd, &st) == 0 &&
        st.st_size == 12);
  if (fd >= 0)
    close(fd);

  /* rename replaces; remove file and directory */
  CHECK(write_file("b.txt", "old-b"));
  CHECK(write_file("a.txt", "new-a-content"));
  CHECK(rename("a.txt", "b.txt") == 0 &&
        file_equals("b.txt", "new-a-content") &&
        access("a.txt", F_OK) != 0);
  /* rename onto itself is a no-op success, not a delete. */
  CHECK(rename("b.txt", "./B.TXT") == 0 &&
        file_equals("b.txt", "new-a-content"));
  /* A missing source must not destroy the destination. */
  CHECK(rename("nope.txt", "b.txt") != 0 &&
        file_equals("b.txt", "new-a-content"));
  /* A read-only destination is still replaced. */
  CHECK(write_file("c.txt", "see") && chmod("b.txt", 0444) == 0 &&
        rename("c.txt", "b.txt") == 0 && file_equals("b.txt", "see"));
  CHECK(remove("b.txt") == 0);
  CHECK(unlink("sub") != 0 && errno == EISDIR);
  CHECK(remove("sub/inner.txt") == 0 && remove("sub") == 0);
  CHECK(write_file("keep.txt", "k"));
  CHECK(rmdir(".") != 0 && errno == ENOTEMPTY);
  CHECK(remove("keep.txt") == 0);

  /* Unlink of an open file (no FILE_SHARE_DELETE on CE; the shim
   * rejects that share bit and fails DeleteFileW on open files):
   * the name goes away at once, the fd stays usable, and the
   * trash copy is deleted once the fd closes. */
  CHECK(write_file("open.txt", "still-here"));
  fd = open("open.txt", O_RDONLY);
  CHECK(fd >= 0);
  CHECK(unlink("open.txt") == 0);
  CHECK(access("open.txt", F_OK) != 0);
  {
    char buf[32] = {0};
    CHECK(fd >= 0 && read(fd, buf, sizeof(buf) - 1) == 10 &&
          strcmp(buf, "still-here") == 0);
  }
  if (fd >= 0)
    close(fd);
  /* A later unlink sweeps the trash; the name stays gone. */
  CHECK(unlink("open.txt") != 0 && errno == ENOENT);

  /* Rename over an open destination: the open fd keeps the old
   * contents; rename of an open source keeps the fd usable. */
  CHECK(write_file("src.txt", "new-data"));
  CHECK(write_file("dst.txt", "old-data"));
  fd = open("dst.txt", O_RDONLY);
  CHECK(fd >= 0);
  CHECK(rename("src.txt", "dst.txt") == 0 &&
        file_equals("dst.txt", "new-data"));
  {
    char buf[32] = {0};
    CHECK(fd >= 0 && read(fd, buf, sizeof(buf) - 1) == 8 &&
          strcmp(buf, "old-data") == 0);
  }
  if (fd >= 0)
    close(fd);
  fd = open("dst.txt", O_RDONLY);
  CHECK(fd >= 0 && rename("dst.txt", "dst2.txt") == 0);
  {
    char buf[32] = {0};
    CHECK(fd >= 0 && read(fd, buf, sizeof(buf) - 1) == 8 &&
          strcmp(buf, "new-data") == 0);
  }
  if (fd >= 0)
    close(fd);
  CHECK(remove("dst2.txt") == 0);

  /* tmpfile relies on unlink-of-open-file. */
  {
    FILE *tf = tmpfile();
    CHECK(tf != NULL);
    if (tf != NULL) {
      char buf[16] = {0};
      CHECK(fwrite("tmpdata", 1, 7, tf) == 7 && fflush(tf) == 0 &&
            fseek(tf, 0, SEEK_SET) == 0 &&
            fread(buf, 1, 7, tf) == 7 && strcmp(buf, "tmpdata") == 0);
      CHECK(fclose(tf) == 0);
    }
  }

  /* utimensat + statvfs + realpath */
  CHECK(write_file("t.txt", "t"));
  struct timespec ts[2] = {{1000000000, 0}, {1234567890, 500000000}};
  CHECK(utimensat(AT_FDCWD, "t.txt", ts, 0) == 0 &&
        stat("t.txt", &st) == 0 && st.st_mtim.tv_sec == 1234567890);
  struct statvfs vfs;
  CHECK(statvfs(".", &vfs) == 0 && vfs.f_blocks > 0 &&
        vfs.f_bavail <= vfs.f_blocks);
  char *rp = realpath("t.txt", NULL);
  CHECK(rp != NULL && strcmp(rp, "/Storage Card/POSIXTEST/t.txt") == 0);
  free(rp);
  CHECK(realpath("nope", NULL) == NULL && errno == ENOENT);
  CHECK(link("t.txt", "t2.txt") != 0 && errno == ENOSYS);
  CHECK(symlink("t.txt", "t3.txt") != 0 && errno == ENOSYS);
  char linkbuf[64];
  CHECK(readlink("t.txt", linkbuf, sizeof(linkbuf)) < 0 &&
        errno == EINVAL);

  /* mmap anonymous + partial munmap */
  void *anon = mmap(NULL, 8192, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  CHECK(anon != MAP_FAILED);
  if (anon != MAP_FAILED) {
    char *p = (char *)anon;
    p[0] = 'x';
    p[8191] = 'y';
    CHECK(p[0] == 'x' && p[8191] == 'y');
    CHECK(mprotect(anon, 4096, PROT_READ) == 0 && p[0] == 'x');
    CHECK(munmap(anon, 4096) == 0 && p[4096] == 0);
    CHECK(munmap(p + 4096, 4096) == 0);
  }

  /* mmap file shared/private */
  CHECK(write_file("mmap.bin", "0123456789abcdef"));
  fd = open("mmap.bin", O_RDWR);
  void *shared = fd >= 0 ? mmap(NULL, 16, PROT_READ | PROT_WRITE,
                                MAP_SHARED, fd, 0)
                         : MAP_FAILED;
  CHECK(shared != MAP_FAILED);
  if (shared != MAP_FAILED) {
    memcpy(shared, "SHARED!", 7);
    CHECK(msync(shared, 16, MS_SYNC) == 0);
    CHECK(munmap(shared, 16) == 0);
  }
  if (fd >= 0)
    close(fd);
  CHECK(file_equals("mmap.bin", "SHARED!789abcdef"));
  fd = open("mmap.bin", O_RDWR);
  void *priv = fd >= 0 ? mmap(NULL, 16, PROT_READ | PROT_WRITE,
                              MAP_PRIVATE, fd, 0)
                       : MAP_FAILED;
  CHECK(priv != MAP_FAILED);
  if (priv != MAP_FAILED) {
    memcpy(priv, "PRIVATE", 7);
    CHECK(munmap(priv, 16) == 0);
  }
  if (fd >= 0)
    close(fd);
  CHECK(file_equals("mmap.bin", "SHARED!789abcdef"));

  /* dlopen */
  CHECK(dlopen("no-such-module-xyz.dll", RTLD_NOW) == NULL &&
        dlerror() != NULL && dlerror() == NULL);
  void *core = dlopen("coredll.dll", RTLD_NOW);
  CHECK(core != NULL);
  if (core != NULL) {
    void (*sleep_fn)(unsigned) =
        (void (*)(unsigned))dlsym(core, "#496");
    CHECK(sleep_fn != NULL);
    if (sleep_fn != NULL)
      sleep_fn(1);
    CHECK(host_posix_sleep_calls() == 1);
    CHECK(dlsym(core, "Sleep") != NULL);
    CHECK(dlsym(core, "NoSuchSymbol") == NULL && dlerror() != NULL);
    CHECK(dlclose(core) == 0);
  }

  /* fd table size: OPEN_MAX/sysconf/getdtablesize agree at 1024,
   * and more than the old 64 fds can be open at once. */
  CHECK(OPEN_MAX == 1024);
  CHECK(sysconf(_SC_OPEN_MAX) == 1024);
  CHECK(sysconf(_SC_IOV_MAX) == IOV_MAX);
  CHECK(getdtablesize() == 1024);
  CHECK(write_file("many.txt", "x"));
  {
    int many[200];
    int opened = 0, maxfd = -1;
    for (int i = 0; i < 200; ++i) {
      many[i] = open("many.txt", O_RDONLY);
      if (many[i] < 0)
        break;
      ++opened;
      if (many[i] > maxfd)
        maxfd = many[i];
    }
    CHECK(opened == 200 && maxfd >= 200);
    /* dup2 onto a high slot, then read through it. */
    int hi = opened > 0 ? dup2(many[0], 1000) : -1;
    CHECK(hi == 1000);
    if (hi >= 0) {
      char b[6] = {0};
      CHECK(read(hi, b, 1) == 1 && b[0] == 'x');
      close(hi);
    }
    for (int i = 0; i < opened; ++i)
      close(many[i]);
  }

  /* pread/pwrite/readv/writev/preadv/pwritev */
  CHECK(write_file("pos.bin", "0123456789abcdef"));
  fd = open("pos.bin", O_RDWR);
  CHECK(fd >= 0);
  if (fd >= 0) {
    char buf[16] = {0};
    CHECK(lseek(fd, 3, SEEK_SET) == 3);
    CHECK(pread(fd, buf, 4, 10) == 4 && memcmp(buf, "abcd", 4) == 0);
    CHECK(lseek(fd, 0, SEEK_CUR) == 3); /* offset untouched */
    CHECK(pwrite(fd, "XY", 2, 6) == 2);
    CHECK(lseek(fd, 0, SEEK_CUR) == 3);
    memset(buf, 0, sizeof(buf));
    CHECK(pread(fd, buf, 16, 0) == 16 &&
          memcmp(buf, "012345XY89abcdef", 16) == 0);
    CHECK(pread(fd, buf, 4, -1) < 0 && errno == EINVAL);
    struct iovec riov[2] = {{buf, 4}, {buf + 4, 4}};
    memset(buf, 0, sizeof(buf));
    CHECK(preadv(fd, riov, 2, 8) == 8 &&
          memcmp(buf, "89abcdef", 8) == 0);
    struct iovec wiov[2] = {{"pq", 2}, {"rs", 2}};
    CHECK(pwritev(fd, wiov, 2, 0) == 4);
    memset(buf, 0, sizeof(buf));
    CHECK(pread(fd, buf, 4, 0) == 4 && memcmp(buf, "pqrs", 4) == 0);
    CHECK(lseek(fd, 0, SEEK_SET) == 0);
    memset(buf, 0, sizeof(buf));
    CHECK(readv(fd, riov, 2) == 8 && memcmp(buf, "pqrs45XY", 8) == 0);
    CHECK(lseek(fd, 0, SEEK_END) == 16);
    CHECK(writev(fd, wiov, 2) == 4);
    memset(buf, 0, sizeof(buf));
    CHECK(pread(fd, buf, 4, 16) == 4 && memcmp(buf, "pqrs", 4) == 0);
    close(fd);
  }
  /* Positioned I/O on a directory / stdin is ESPIPE/EISDIR. */
  fd = open(".", O_RDONLY);
  CHECK(fd >= 0);
  if (fd >= 0) {
    char b[4];
    CHECK(pread(fd, b, 4, 0) < 0 && errno == EISDIR);
    close(fd);
  }
  {
    char b[4];
    CHECK(pread(0, b, 4, 0) < 0 && errno == ESPIPE);
  }

  printf("host_posix_test %s fails=%d\n", fails == 0 ? "PASS" : "FAIL",
         fails);
  fflush(stdout);
  return fails == 0 ? 0 : 1;
}
