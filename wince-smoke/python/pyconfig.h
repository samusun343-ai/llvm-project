/* Hand-written minimal pyconfig.h for CPython 3.13.9 on WinCE
 * (armv5te-unknown-wince + libc-min), replacing the configure output.
 * See design/python.md for the rationale of every choice.
 *
 * Platform identity: the POSIX route.  The build undefines _WIN32
 * (-U_WIN32) so CPython does not take its MS_WINDOWS path (which
 * requires a desktop-width windows.h and Win32 entry points this
 * device does not have, e.g. GetCurrentProcessId); instead it sees
 * a generic POSIX platform over libc-min: posix module (not nt),
 * dynload_shlib over dlopen, '/' paths, UTF-8 filesystem encoding.
 * __WINCE__/UNDER_CE/_WIN32_WCE stay defined for libc-min headers.
 */
#ifndef Py_PYCONFIG_H
#define Py_PYCONFIG_H

/* Identity */
#define SOABI "cpython-313-armv5te-wince"
#define Py_PLATFORM "wince"
#define MULTIARCH "armv5te-unknown-wince"
#define PACKAGE_NAME "python"
#define PACKAGE_STRING "python 3.13.9"
#define PACKAGE_TARNAME "python"
#define PACKAGE_VERSION "3.13.9"
#define PACKAGE_BUGREPORT "https://github.com/python/cpython/issues/"
#define PACKAGE_URL "https://www.python.org/"
#define _PYTHONFRAMEWORK ""
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE 1

/* Sizes: ARMv5TE, ILP32, soft-float, wchar_t 2 bytes (UTF-16),
 * off_t 64-bit (libc-min Phase 2c), time_t 64-bit (libc-min),
 * pthread_t is a pointer, pthread_key_t is unsigned int. */
#define SIZEOF_VOID_P 4
#define SIZEOF_SIZE_T 4
#define SIZEOF_UINTPTR_T 4
#define SIZEOF_INT 4
#define SIZEOF_LONG 4
#define SIZEOF_SHORT 2
#define SIZEOF_LONG_LONG 8
#define SIZEOF_FLOAT 4
#define SIZEOF_DOUBLE 8
#define SIZEOF_LONG_DOUBLE 8
#define SIZEOF_WCHAR_T 2
#define SIZEOF_OFF_T 8
#define SIZEOF_PID_T 4
#define SIZEOF_TIME_T 8
#define SIZEOF_FPOS_T 8
#define SIZEOF_PTHREAD_T 4
#define SIZEOF_PTHREAD_KEY_T 4
#define SIZEOF__BOOL 1
#define ALIGNOF_LONG 4
#define ALIGNOF_SIZE_T 4
#define ALIGNOF_MAX_ALIGN_T 8
#define HAVE_LONG_DOUBLE 1
#define HAVE_SSIZE_T 1
#define HAVE_USABLE_WCHAR_T 1
#define PTHREAD_KEY_T_IS_COMPATIBLE_WITH_INT 1
#define DOUBLE_IS_LITTLE_ENDIAN_IEEE754 1
#define SIGNED_RIGHT_SHIFT_ZERO_FILLS 1
#define PYLONG_BITS_IN_DIGIT 30

/* Headers present in libc-min (+ clang resource headers) */
#define STDC_HEADERS 1
#define HAVE_STDINT_H 1
#define HAVE_INTTYPES_H 1
#define HAVE_STDIO_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STRING_H 1
#define HAVE_ERRNO_H 1
#define HAVE_UNISTD_H 1
#define HAVE_FCNTL_H 1
#define HAVE_DIRENT_H 1
#define HAVE_DLFCN_H 1
#define HAVE_IO_H 1
#define HAVE_DIRECT_H 1
#define HAVE_PROCESS_H 1
#define HAVE_LANGINFO_H 1
#define HAVE_NETDB_H 1
#define HAVE_NETINET_IN_H 1
#define HAVE_POLL_H 1
#define HAVE_PTHREAD_H 1
#define HAVE_SCHED_H 1
#define HAVE_SETJMP_H 1
#define HAVE_SIGNAL_H 1
#define HAVE_WCHAR_H 1
#define HAVE_SYS_FILE_H 1
#define HAVE_SYS_IOCTL_H 1
#define HAVE_SYS_MMAN_H 1
#define HAVE_SYS_SELECT_H 1
#define HAVE_SYS_SOCKET_H 1
#define HAVE_SYS_STAT_H 1
#define HAVE_SYS_STATVFS_H 1
#define HAVE_SYS_TIME_H 1
#define HAVE_SYS_TYPES_H 1
#define HAVE_SYS_UIO_H 1
#define HAVE_SYS_WAIT_H 1
#define HAVE_SYS_RANDOM_H 1
#define SYS_SELECT_WITH_SYS_TIME 1

/* struct stat: st_atim/st_mtim/st_ctim timespecs, blksize/blocks/rdev */
#define HAVE_STAT_TV_NSEC 1
#define HAVE_STRUCT_STAT_ST_BLKSIZE 1
#define HAVE_STRUCT_STAT_ST_BLOCKS 1
#define HAVE_STRUCT_STAT_ST_RDEV 1
#define HAVE_DIRENT_D_TYPE 1
#define HAVE_DIRFD 1
#define HAVE_DEVICE_MACROS 1
#define MAJOR_IN_SYSMACROS 1

/* Core C / POSIX functions libc-min implements */
#define HAVE_CLOCK 1
#define HAVE_CLOCK_GETRES 1
#define HAVE_CLOCK_GETTIME 1
#define HAVE_CLOCK_T 1
#define HAVE_NANOSLEEP 1
#define HAVE_MKTIME 1
#define HAVE_TIMEGM 1
#define HAVE_STRFTIME 1
#define HAVE_SETLOCALE 1
#define HAVE_SETVBUF 1
#define HAVE_SNPRINTF 1
#define HAVE_GETC_UNLOCKED 1
#define HAVE_TMPFILE 1
#define HAVE_TMPNAM 1
#define HAVE_TMPNAM_R 1
#define HAVE_SYSTEM 1
#define HAVE_WORKING_TZSET 1
#define HAVE_TZNAME 1
#define HAVE_STRUCT_TM_TM_ZONE 1
#define HAVE_DECL_TZNAME 1
#define HAVE_MBRTOWC 1
#define HAVE_WCSCOLL 1
#define HAVE_WCSFTIME 1
#define HAVE_WCSXFRM 1
#define HAVE_WMEMCMP 1
#define HAVE_ACOSH 1
#define HAVE_ASINH 1
#define HAVE_ATANH 1
#define HAVE_ERF 1
#define HAVE_ERFC 1
#define HAVE_EXPM1 1
#define HAVE_LOG1P 1
#define HAVE_LOG2 1

/* fd / file / path layer (src/file.c, src/posix.c) */
#define HAVE_DUP 1
#define HAVE_DUP2 1
#define HAVE_PIPE 1
#define HAVE_FACCESSAT 1
#define HAVE_FCHMOD 1
#define HAVE_FCHMODAT 1
#define HAVE_FCHOWN 1
#define HAVE_FDATASYNC 1
#define HAVE_FDOPENDIR 1
#define HAVE_FLOCK 1
#define HAVE_FPATHCONF 1
#define HAVE_FSEEKO 1
#define HAVE_FSTATAT 1
#define HAVE_FSTATVFS 1
#define HAVE_FSYNC 1
#define HAVE_FTELLO 1
#define HAVE_FTRUNCATE 1
#define HAVE_FUTIMENS 1
#define HAVE_FUTIMES 1
#define HAVE_GETPAGESIZE 1
#define HAVE_GETPID 1
#define HAVE_GETUID 1
#define HAVE_GETEUID 1
#define HAVE_GETGID 1
#define HAVE_GETEGID 1
#define HAVE_CHMOD 1
#define HAVE_CHOWN 1
#define HAVE_LCHOWN 1
#define HAVE_LINK 1
#define HAVE_LSTAT 1
#define HAVE_MKDIRAT 1
#define HAVE_OPENAT 1
#define HAVE_OPENDIR 1
#define HAVE_PATHCONF 1
/* Positioned/vectored I/O in libc-min src/file.c (pread/pwrite are
 * save-offset/seek/restore, not atomic vs concurrent offset moves;
 * see unistd.h).  Enables os.pread/os.pwrite/os.readv/os.writev/
 * os.preadv/os.pwritev. */
#define HAVE_PREAD 1
#define HAVE_PWRITE 1
#define HAVE_READV 1
#define HAVE_WRITEV 1
#define HAVE_PREADV 1
#define HAVE_PWRITEV 1
#define HAVE_GETDTABLESIZE 1
#define HAVE_READLINK 1
#define HAVE_REALPATH 1
#define HAVE_RENAMEAT 1
#define HAVE_STATVFS 1
#define HAVE_SYMLINK 1
#define HAVE_SYSCONF 1
#define HAVE_TRUNCATE 1
#define HAVE_UNLINKAT 1
#define HAVE_UTIMENSAT 1
#define HAVE_UTIMES 1
#define HAVE_WAIT 1
#define HAVE_WAITPID 1
#define HAVE_LARGEFILE_SUPPORT 1

/* Threads: pthread over CreateThread/CRITICAL_SECTION/event */
#define _POSIX_THREADS 1
#define _REENTRANT 1
#define HAVE_PTHREAD_DESTRUCTOR 1
#define HAVE_SCHED_GET_PRIORITY_MAX 1

/* Signals: synchronous-only model (src/exit.c); sigaction surface
 * exists, asynchronous delivery does not. */
#define HAVE_SIGACTION 1
#define HAVE_PAUSE 1
#define HAVE_SIGFILLSET 1
#define HAVE_SIGNAL_H 1
#define RETSIGTYPE void

/* dlopen over LoadLibraryW/GetProcAddressA (+ "#ordinal") */
#define HAVE_DLOPEN 1
#define HAVE_DYNAMIC_LOADING 1
#define HAVE_DECL_RTLD_GLOBAL 1
#define HAVE_DECL_RTLD_LAZY 1
#define HAVE_DECL_RTLD_LOCAL 1
#define HAVE_DECL_RTLD_NOW 1

/* mmap: VirtualAlloc approximation (copy-in, write-back on
 * msync/munmap for MAP_SHARED; no cross-process coherence) */
#define HAVE_MMAP 1
#define HAVE_MADVISE 1

/* Sockets: BSD layer over ws2 (src/socket.c) */
#define HAVE_SOCKET 1
#define HAVE_BIND 1
#define HAVE_LISTEN 1
#define HAVE_ACCEPT 1
#define HAVE_CONNECT 1
#define HAVE_SENDTO 1
#define HAVE_RECVFROM 1
#define HAVE_SETSOCKOPT 1
#define HAVE_GETSOCKNAME 1
#define HAVE_GETPEERNAME 1
#define HAVE_SHUTDOWN 1
#define HAVE_POLL 1
#define HAVE_ADDRINFO 1
#define HAVE_GETADDRINFO 1
#define HAVE_GETNAMEINFO 1
#define HAVE_GETHOSTBYNAME 1
#define HAVE_GETHOSTNAME 1
#define HAVE_INET_ATON 1
#define HAVE_INET_NTOA 1
#define HAVE_INET_PTON 1
#define HAVE_SOCKADDR_STORAGE 1
#define HAVE_SOCKLEN_T 1
#define ENABLE_IPV6 1

/* Entropy: getentropy over the device CSPRNG (rand_s @2655),
 * implemented in libc-min src/stdlib.c. */
#define HAVE_GETENTROPY 1
#define HAVE_UUID_UUID_H 1
#define HAVE_UUID_GENERATE_TIME_SAFE 1

/* Compiler features (clang, ARMv5TE) */
#define HAVE_BUILTIN_ATOMIC 1
#define HAVE_COMPUTED_GOTOS 1
#define USE_COMPUTED_GOTOS 1
#define HAVE_PROTOTYPES 1

/* Build choices */
#define WITH_PYMALLOC 1
#define HAVE_SYS_TIMES_H 1
#define HAVE_TIMES 1
#define WITH_DOC_STRINGS 1
#define WITH_DECIMAL_CONTEXTVAR 1
#define PY_BUILTIN_HASHLIB_HASHES 1
#define PY_COERCE_C_LOCALE 0

/* Deliberately NOT defined (see design/python.md classification):
 * HAVE_FORK/HAVE_VFORK/HAVE_EXECV (no process model),
 * HAVE_GETRANDOM (getentropy instead), HAVE_KILL (no other
 * processes; kill(pid=1) would need a policy), HAVE_ALARM/
 * HAVE_SETITIMER/HAVE_GETITIMER, HAVE_SIGALTSTACK,
 * HAVE_SENDFILE/HAVE_COPY_FILE_RANGE (no general-form need yet;
 * os.sendfile stays absent), HAVE_EPOLL,
 * HAVE_PTY_H/HAVE_OPENPTY, HAVE_GRP_H/HAVE_GETPWUID (no passwd
 * database), HAVE_TERMIOS_H, HAVE_SYS_RESOURCE_H, HAVE_SPAWN_H,
 * HAVE_UUID_H, HAVE_ZLIB_H (zlib is a separate OSS build; the
 * zlib module can link it later), Py_ENABLE_SHARED, Py_GIL_DISABLED,
 * WITH_MIMALLOC, PY_HAVE_PERF_TRAMPOLINE, HAVE_GCC_UINT128_T
 * (32-bit ARM clang has no __int128). */

#endif /* Py_PYCONFIG_H */
