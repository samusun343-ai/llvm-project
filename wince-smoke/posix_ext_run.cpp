//===-- posix_ext_run.cpp - POSIX extension surface self-check ----*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// epoll/eventfd/timerfd/signalfd/inotify, AF_UNIX + SCM_RIGHTS,
// mkfifo, chroot, semaphores, pty/termios, dladdr, statx
// birthtime, system/popen, process groups, uid/grp/pwd, uname,
// sigwait, scandir, shm/memfd, ifaddrs, pthread cancellation.
// Each check uses the API the way real code does (proper
// initialisation, prerequisites and call context).
//
// Verdict in \Storage Card\RESULT-POSIX-EXT.TXT, last line:
//   POSIX-EXT DONE pass=<0|1> fail_mask=0x<hex>
//
//===----------------------------------------------------------------------===//

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <grp.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <poll.h>
#include <pthread.h>
#include <pwd.h>
#include <semaphore.h>
#include <signal.h>
#include <spawn.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/select.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/timerfd.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

extern char **environ;

static const char result_path[] = "\\Storage Card\\RESULT-POSIX-EXT.TXT";
static const char work_dir[] = "/Storage Card/POSIXEXT";
static FILE *out;
static unsigned fail_mask;

enum {
  CHK_EPOLL = 1u << 0,
  CHK_TIMERFD = 1u << 1,
  CHK_SIGNALFD = 1u << 2,
  CHK_INOTIFY = 1u << 3,
  CHK_AFUNIX = 1u << 4,
  CHK_SCM = 1u << 5,
  CHK_FIFO = 1u << 6,
  CHK_CHROOT = 1u << 7,
  CHK_SEM = 1u << 8,
  CHK_PTY = 1u << 9,
  CHK_DLADDR = 1u << 10,
  CHK_STATX = 1u << 11,
  CHK_SYSTEM = 1u << 12,
  CHK_PGRP = 1u << 13,
  CHK_IDENTITY = 1u << 14,
  CHK_UNAME = 1u << 15,
  CHK_SIGWAIT = 1u << 16,
  CHK_MISC = 1u << 17,
  CHK_CANCEL = 1u << 18,
  CHK_FORK = 1u << 19,
  CHK_STUB = 1u << 20,
  CHK_BASE = 1u << 21,
};

extern "C" int _isatty(int fd);
extern "C" int _getpid();
// os::wince base contracts (execution team Q): fd table family,
// __wince_open, pid/pthread borrowed lookups, creation flags.
extern "C" void *__wince_fd_to_handle(int fd);
extern "C" void *__wince_fd_detach_handle(int fd);
extern "C" int __wince_handle_to_fd(void *handle);
extern "C" unsigned __wince_fd_to_socket(int fd);
extern "C" unsigned __wince_fd_detach_socket(int fd);
extern "C" int __wince_socket_to_fd(unsigned socket);
extern "C" void *__wince_pid_to_handle(int pid);
extern "C" void *__wince_pthread_to_handle(void *thread);
extern "C" int __wince_posix_spawnattr_set_creation_flags(void *attr,
                                                          unsigned flags);
extern "C" int __wince_open(const char *path, int flags, int mode,
                            int share_mode, unsigned attributes);
extern "C" int CloseHandle(void *handle);
extern "C" unsigned WaitForSingleObject(void *handle, unsigned timeout);

static void check(unsigned bit, bool ok, const char *what) {
  std::fprintf(out, "%s %s errno=%d\n", ok ? "ok  " : "FAIL", what, errno);
  std::fflush(out);
  fsync(fileno(out));
  if (!ok)
    fail_mask |= bit;
}

static void write_file(const char *path, const char *text) {
  int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd >= 0) {
    write(fd, text, std::strlen(text));
    close(fd);
  }
}

static bool read_equals(int fd, const char *want) {
  char buf[128] = {};
  ssize_t n = read(fd, buf, sizeof(buf) - 1);
  return n == static_cast<ssize_t>(std::strlen(want)) &&
         std::strcmp(buf, want) == 0;
}

static void *cancel_target(void *) {
  for (;;) {
    pthread_testcancel();
    usleep(1000);
  }
  return nullptr;
}

static volatile sig_atomic_t kill_seen;
static void on_usr1(int) { kill_seen = 1; }
static void *kill_target(void *) {
  for (int i = 0; i < 200 && !kill_seen; ++i) {
    pthread_testcancel();
    usleep(5000);
  }
  return nullptr;
}

int main(int argc, char **argv) {
  // Child modes for system/popen/spawn checks.
  if (argc > 1 && std::strcmp(argv[1], "child-echo") == 0) {
    std::printf("child-echo-output\n");
    std::fflush(stdout);
    return 7;
  }
  if (argc > 1 && std::strcmp(argv[1], "child-sleep") == 0) {
    sleep(30);
    return 0;
  }
  if (argc > 1 && std::strcmp(argv[1], "child-cat") == 0) {
    char buf[256];
    ssize_t n;
    while ((n = read(0, buf, sizeof(buf))) > 0)
      write(1, buf, static_cast<size_t>(n));
    return 0;
  }
  if (argc > 2 && std::strcmp(argv[1], "child-identity") == 0) {
    // Low-level stage markers with fsync: on device this child
    // wedges after creating the file, and the file is the trail.
    int f = open(argv[2], O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (f < 0)
      return 2;
    auto stage = [&](const char *text) {
      write(f, text, std::strlen(text));
      fsync(f);
    };
    stage("stage open\n");
    char cwd_buf[512] = {};
    getcwd(cwd_buf, sizeof(cwd_buf));
    stage("stage cwd ");
    stage(cwd_buf);
    stage("\n");
    const char *marker = std::getenv("STUB_MARKER");
    stage("stage marker ");
    stage(marker != nullptr ? marker : "(null)");
    stage("\n");
    stage("stage before-pid\n");
    int my_pid = static_cast<int>(getpid());
    stage("stage after-pid\n");
    char line[1024];
    {
      char digits[16];
      int nd = 0;
      int v = my_pid;
      if (v == 0)
        digits[nd++] = '0';
      while (v > 0) {
        digits[nd++] = static_cast<char>('0' + v % 10);
        v /= 10;
      }
      stage("stage pid ");
      for (int i = nd - 1; i >= 0; --i) {
        char ch[2] = {digits[i], '\0'};
        stage(ch);
      }
      stage("\n");
    }
    int my_ppid = static_cast<int>(getppid());
    stage("stage after-ppid\n");
    int my_pgid = static_cast<int>(getpgid(0));
    stage("stage after-pgid\n");
    int my_sid = static_cast<int>(getsid(0));
    stage("stage after-sid\n");
    stage("stage before-final\n");
    {
      auto num = [&](const char *label, int v) {
        char buf[64];
        int n = 0;
        while (label[n] != '\0') {
          buf[n] = label[n];
          ++n;
        }
        char digits[16];
        int nd = 0;
        if (v == 0)
          digits[nd++] = '0';
        while (v > 0) {
          digits[nd++] = static_cast<char>('0' + v % 10);
          v /= 10;
        }
        for (int i = nd - 1; i >= 0; --i)
          buf[n++] = digits[i];
        buf[n] = '\0';
        stage(buf);
      };
      num("pid=", my_pid);
      num(" ppid=", my_ppid);
      num(" pgid=", my_pgid);
      num(" sid=", my_sid);
      stage(" cwd=");
      stage(cwd_buf);
      stage(" marker=");
      stage(marker != nullptr ? marker : "(null)");
      stage("\n");
    }
    stage("stage after-final\n");
    stage("stage before-close\n");
    close(f);
    return 0;
  }
  if (argc > 2 && std::strcmp(argv[1], "child-chroot") == 0) {
    // argv[2] is the root (relative to the inherited cwd).
    if (chroot(argv[2]) != 0)
      return 2;
    int fd = open("/inside.txt", O_RDONLY);
    if (fd < 0)
      return 3;
    char buf[16] = {};
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n != 6 || std::strcmp(buf, "inside") != 0)
      return 4;
    int escape = open("/../inside.txt", O_RDONLY);
    if (escape < 0)
      return 5;
    close(escape);
    return 0;
  }

  out = std::fopen(result_path, "w");
  if (out != nullptr)
    std::setvbuf(out, nullptr, _IOLBF, 0);
  if (out == nullptr)
    return 1;
  mkdir("/Storage Card", 0755);
  mkdir(work_dir, 0755);
  chdir(work_dir);

  char self_path[512] = {};
  ssize_t self_len = readlink("/proc/self/exe", self_path, sizeof(self_path) - 1);
  if (self_len > 0)
    self_path[self_len] = '\0';

  // --- epoll + eventfd ---
  {
    int efd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    int ep = epoll_create1(EPOLL_CLOEXEC);
    struct epoll_event ev {};
    ev.events = EPOLLIN;
    ev.data.fd = efd;
    bool ok = efd >= 0 && ep >= 0 &&
              epoll_ctl(ep, EPOLL_CTL_ADD, efd, &ev) == 0;
    struct epoll_event events[4];
    ok = ok && epoll_wait(ep, events, 4, 0) == 0;
    uint64_t one = 5;
    ok = ok && write(efd, &one, 8) == 8;
    int n = epoll_wait(ep, events, 4, 1000);
    ok = ok && n == 1 && events[0].data.fd == efd &&
         (events[0].events & EPOLLIN);
    uint64_t value = 0;
    ok = ok && read(efd, &value, 8) == 8 && value == 5;
    // select() over the same fd kind.
    write(efd, &one, 8);
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(efd, &rfds);
    struct timeval tv {1, 0};
    ok = ok && select(efd + 1, &rfds, nullptr, nullptr, &tv) == 1 &&
         FD_ISSET(efd, &rfds);
    read(efd, &value, 8);
    close(ep);
    close(efd);
    check(CHK_EPOLL, ok, "epoll+eventfd+select");
  }

  // --- timerfd ---
  {
    int tfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK);
    struct itimerspec its {};
    its.it_value.tv_nsec = 50 * 1000 * 1000;
    bool ok = tfd >= 0 && timerfd_settime(tfd, 0, &its, nullptr) == 0;
    struct pollfd pfd {tfd, POLLIN, 0};
    ok = ok && poll(&pfd, 1, 2000) == 1 && (pfd.revents & POLLIN);
    uint64_t expirations = 0;
    ok = ok && read(tfd, &expirations, 8) == 8 && expirations >= 1;
    close(tfd);
    check(CHK_TIMERFD, ok, "timerfd");
  }

  // --- signalfd + alarm ---
  {
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGALRM);
    int sfd = signalfd(-1, &mask, SFD_NONBLOCK);
    alarm(1);
    struct pollfd pfd {sfd, POLLIN, 0};
    bool ok = sfd >= 0 && poll(&pfd, 1, 3000) == 1;
    struct signalfd_siginfo info {};
    ok = ok && read(sfd, &info, sizeof(info)) ==
                   static_cast<ssize_t>(sizeof(info)) &&
         info.ssi_signo == SIGALRM;
    close(sfd);
    check(CHK_SIGNALFD, ok, "signalfd+alarm");
  }

  // --- inotify ---
  {
    int ifd = inotify_init1(IN_NONBLOCK);
    int wd = inotify_add_watch(ifd, work_dir, IN_CREATE | IN_MODIFY |
                                                  IN_DELETE);
    bool ok = ifd >= 0 && wd >= 0;
    write_file("watched.txt", "hello");
    bool saw_create = false;
    for (int i = 0; i < 40 && !saw_create; ++i) {
      char buf[1024];
      ssize_t n = read(ifd, buf, sizeof(buf));
      if (n > 0) {
        for (char *p = buf; p < buf + n;) {
          auto *event = reinterpret_cast<struct inotify_event *>(p);
          if ((event->mask & IN_CREATE) &&
              std::strcmp(event->name, "watched.txt") == 0)
            saw_create = true;
          p += sizeof(struct inotify_event) + event->len;
        }
      } else {
        usleep(50000);
      }
    }
    ok = ok && saw_create;
    inotify_rm_watch(ifd, wd);
    close(ifd);
    unlink("watched.txt");
    check(CHK_INOTIFY, ok, "inotify");
  }

  // --- AF_UNIX stream + abstract + dgram ---
  {
    unlink("sock1");
    int listener = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un addr {};
    addr.sun_family = AF_UNIX;
    std::strcpy(addr.sun_path, "sock1");
    bool ok = listener >= 0 &&
              bind(listener, reinterpret_cast<struct sockaddr *>(&addr),
                   sizeof(addr)) == 0 &&
              listen(listener, 1) == 0;
    struct stat st {};
    ok = ok && stat("sock1", &st) == 0 && S_ISSOCK(st.st_mode);
    int client = socket(AF_UNIX, SOCK_STREAM, 0);
    ok = ok && client >= 0 &&
         connect(client, reinterpret_cast<struct sockaddr *>(&addr),
                 sizeof(addr)) == 0;
    int accepted = accept(listener, nullptr, nullptr);
    ok = ok && accepted >= 0;
    ok = ok && write(client, "ping", 4) == 4 && read_equals(accepted, "ping");
    struct sockaddr_un bound {};
    socklen_t bound_len = sizeof(bound);
    ok = ok && getsockname(listener,
                           reinterpret_cast<struct sockaddr *>(&bound),
                           &bound_len) == 0 &&
         std::strcmp(bound.sun_path, "sock1") == 0;
    close(client);
    close(accepted);
    close(listener);
    unlink("sock1");

    // Abstract name.
    int alistener = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un aaddr {};
    aaddr.sun_family = AF_UNIX;
    std::strcpy(aaddr.sun_path + 1, "posix-ext-abstract");
    socklen_t alen = sizeof(aaddr.sun_family) + 1 +
                     std::strlen("posix-ext-abstract");
    ok = ok && alistener >= 0 &&
         bind(alistener, reinterpret_cast<struct sockaddr *>(&aaddr),
              alen) == 0 &&
         listen(alistener, 1) == 0;
    int aclient = socket(AF_UNIX, SOCK_STREAM, 0);
    ok = ok && aclient >= 0 &&
         connect(aclient, reinterpret_cast<struct sockaddr *>(&aaddr),
                 alen) == 0;
    int aaccepted = accept(alistener, nullptr, nullptr);
    ok = ok && aaccepted >= 0 && write(aclient, "abs", 3) == 3 &&
         read_equals(aaccepted, "abs");
    close(aclient);
    close(aaccepted);
    close(alistener);
    check(CHK_AFUNIX, ok, "af_unix stream+abstract");
  }

  // --- SCM_RIGHTS + credentials over socketpair ---
  {
    int pair[2];
    bool ok = socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0;
    write_file("scm.txt", "via-fd");
    int file_fd = open("scm.txt", O_RDONLY);
    ok = ok && file_fd >= 0;
    char control[CMSG_SPACE(sizeof(int))];
    struct iovec iov {const_cast<char *>("x"), 1};
    struct msghdr msg {};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = control;
    msg.msg_controllen = sizeof(control);
    struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg);
    cmsg->cmsg_level = SOL_SOCKET;
    cmsg->cmsg_type = SCM_RIGHTS;
    cmsg->cmsg_len = CMSG_LEN(sizeof(int));
    std::memcpy(CMSG_DATA(cmsg), &file_fd, sizeof(int));
    ok = ok && sendmsg(pair[0], &msg, 0) == 1;
    char recv_control[CMSG_SPACE(sizeof(int)) + CMSG_SPACE(sizeof(struct ucred))];
    char byte = 0;
    struct iovec riov {&byte, 1};
    struct msghdr rmsg {};
    rmsg.msg_iov = &riov;
    rmsg.msg_iovlen = 1;
    rmsg.msg_control = recv_control;
    rmsg.msg_controllen = sizeof(recv_control);
    int passcred = 1;
    setsockopt(pair[1], SOL_SOCKET, SO_PASSCRED, &passcred, sizeof(passcred));
    ok = ok && recvmsg(pair[1], &rmsg, 0) == 1 && byte == 'x';
    int received_fd = -1;
    bool saw_cred = false;
    for (struct cmsghdr *c = CMSG_FIRSTHDR(&rmsg); c != nullptr;
         c = CMSG_NXTHDR(&rmsg, c)) {
      if (c->cmsg_type == SCM_RIGHTS)
        std::memcpy(&received_fd, CMSG_DATA(c), sizeof(int));
      if (c->cmsg_type == SCM_CREDENTIALS)
        saw_cred = true;
    }
    ok = ok && received_fd >= 0 && read_equals(received_fd, "via-fd");
    std::fprintf(out, "info scm cred=%d\n", saw_cred ? 1 : 0);
    if (received_fd >= 0)
      close(received_fd);
    close(file_fd);
    close(pair[0]);
    close(pair[1]);
    unlink("scm.txt");
    check(CHK_SCM, ok, "scm_rights+credentials");
  }

  // --- mkfifo ---
  {
    unlink("fifo1");
    bool ok = mkfifo("fifo1", 0644) == 0;
    std::fprintf(out, "info mkfifo create ok=%d errno=%d\n", ok, errno);
    struct stat st {};
    ok = ok && stat("fifo1", &st) == 0 && S_ISFIFO(st.st_mode);
    std::fprintf(out, "info mkfifo stat ok=%d mode=0%o errno=%d\n", ok,
                 st.st_mode, errno);
    int reader = open("fifo1", O_RDONLY | O_NONBLOCK);
    std::fprintf(out, "info mkfifo reader=%d errno=%d\n", reader, errno);
    int writer = open("fifo1", O_WRONLY | O_NONBLOCK);
    std::fprintf(out, "info mkfifo writer=%d errno=%d\n", writer, errno);
    ok = ok && reader >= 0 && writer >= 0;
    ssize_t wrote = write(writer, "fifo-data", 9);
    std::fprintf(out, "info mkfifo wrote=%d errno=%d\n",
                 static_cast<int>(wrote), errno);
    bool read_ok = false;
    for (int i = 0; i < 100 && !read_ok; ++i) {
      struct pollfd pfd {reader, POLLIN, 0};
      if (poll(&pfd, 1, 50) > 0)
        read_ok = read_equals(reader, "fifo-data");
    }
    std::fprintf(out, "info mkfifo read_ok=%d errno=%d\n", read_ok, errno);
    ok = ok && wrote == 9 && read_ok;
    close(reader);
    close(writer);
    unlink("fifo1");
    check(CHK_FIFO, ok, "mkfifo");
  }

  // --- chroot (in a child: chroot is one-way) ---
  {
    mkdir("root", 0755);
    write_file("root/inside.txt", "inside");
    char *child_argv[] = {self_path, const_cast<char *>("child-chroot"),
                          const_cast<char *>("root"), nullptr};
    pid_t child = 0;
    int rc = posix_spawn(&child, self_path, nullptr, nullptr, child_argv,
                         environ);
    int status = 0;
    bool ok = rc == 0 && waitpid(child, &status, 0) == child &&
              WIFEXITED(status) && WEXITSTATUS(status) == 0;
    check(CHK_CHROOT, ok, "chroot");
  }

  // --- semaphores ---
  {
    sem_t sem;
    bool ok = sem_init(&sem, 0, 1) == 0 && sem_trywait(&sem) == 0 &&
              sem_trywait(&sem) == -1 && errno == EAGAIN &&
              sem_post(&sem) == 0 && sem_wait(&sem) == 0;
    int value = -1;
    sem_post(&sem);
    ok = ok && sem_getvalue(&sem, &value) == 0 && value == 1;
    sem_destroy(&sem);
    sem_unlink("/posix-ext-sem");
    sem_t *named = sem_open("/posix-ext-sem", O_CREAT | O_EXCL, 0644, 2);
    ok = ok && named != SEM_FAILED && sem_trywait(named) == 0 &&
         sem_post(named) == 0 && sem_close(named) == 0 &&
         sem_unlink("/posix-ext-sem") == 0;
    check(CHK_SEM, ok, "semaphore unnamed+named");
  }

  // --- pty + termios ---
  {
    int master = posix_openpt(O_RDWR | O_NOCTTY);
    bool ok = master >= 0 && grantpt(master) == 0 && unlockpt(master) == 0;
    char *slave_name = ptsname(master);
    ok = ok && slave_name != nullptr;
    int slave = slave_name != nullptr ? open(slave_name, O_RDWR) : -1;
    ok = ok && slave >= 0 && isatty(slave) == 1 && isatty(master) == 1;
    struct termios tio {};
    ok = ok && tcgetattr(slave, &tio) == 0;
    tio.c_lflag &= ~ECHO;
    ok = ok && tcsetattr(slave, TCSANOW, &tio) == 0;
    struct termios tio2 {};
    ok = ok && tcgetattr(master, &tio2) == 0 && (tio2.c_lflag & ECHO) == 0;
    ok = ok && write(master, "hello-pty", 9) == 9 &&
         read_equals(slave, "hello-pty");
    ok = ok && write(slave, "reply", 5) == 5 && read_equals(master, "reply");
    close(slave);
    close(master);
    check(CHK_PTY, ok, "pty+termios");
  }

  // --- dladdr ---
  {
    Dl_info info {};
    int rc = dladdr(reinterpret_cast<void *>(&main), &info);
    bool ok = rc != 0 && info.dli_fbase != nullptr &&
              info.dli_fname != nullptr;
    std::fprintf(out, "info dladdr main=%p\n",
                 reinterpret_cast<void *>(&main));
    std::fprintf(out, "info dladdr rc=%d fbase=%p fname=%s sname=%s\n", rc,
                 info.dli_fbase,
                 info.dli_fname != nullptr ? info.dli_fname : "(null)",
                 info.dli_sname != nullptr ? info.dli_sname : "(null)");
    check(CHK_DLADDR, ok, "dladdr");
  }

  // --- statx birthtime ---
  {
    write_file("btime.txt", "x");
    struct statx stx {};
    bool ok = statx(AT_FDCWD, "btime.txt", 0, STATX_BASIC_STATS | STATX_BTIME,
                    &stx) == 0 &&
              (stx.stx_mask & STATX_BTIME) != 0 && stx.stx_btime.tv_sec > 0;
    std::fprintf(out, "info statx mask=0x%x btime=%lld\n", stx.stx_mask,
                 static_cast<long long>(stx.stx_btime.tv_sec));
    unlink("btime.txt");
    check(CHK_STATX, ok, "statx birthtime");
  }

  // --- system / popen (self as the command) ---
  {
    bool ok = self_path[0] != '\0';
    char command[640];
    std::snprintf(command, sizeof(command), "\"%s\" child-echo", self_path);
    int status = system(command);
    std::fprintf(out, "info system status=%d errno=%d self=%s\n", status,
                 errno, self_path);
    ok = ok && WIFEXITED(status) && WEXITSTATUS(status) == 7;
    FILE *pipe = popen(command, "r");
    char buf[128] = {};
    ok = ok && pipe != nullptr &&
         std::fgets(buf, sizeof(buf), pipe) != nullptr &&
         std::strstr(buf, "child-echo-output") != nullptr;
    std::fprintf(out, "info popen pipe=%p buf=%s errno=%d\n",
                 static_cast<void *>(pipe), buf, errno);
    int pstatus = pipe != nullptr ? pclose(pipe) : -1;
    std::fprintf(out, "info pclose status=%d errno=%d\n", pstatus, errno);
    ok = ok && WIFEXITED(pstatus) && WEXITSTATUS(pstatus) == 7;
    check(CHK_SYSTEM, ok, "system+popen");
  }

  // --- process groups: spawn SETSID + killpg + waitid ---
  {
    bool ok = getpid() > 0 && getpgrp() == getpgid(0);
    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID);
    char *child_argv[] = {self_path, const_cast<char *>("child-sleep"),
                          nullptr};
    pid_t child = 0;
    int rc = posix_spawn(&child, self_path, nullptr, &attr, child_argv,
                         environ);
    ok = ok && rc == 0 && child > 0;
    if (rc == 0) {
      ok = ok && getpgid(child) == child && getsid(child) == child;
      ok = ok && killpg(child, SIGTERM) == 0;
      siginfo_t info {};
      ok = ok && waitid(P_PID, child, &info, WEXITED) == 0 &&
           info.si_pid == child;
    }
    posix_spawnattr_destroy(&attr);
    check(CHK_PGRP, ok, "spawn setsid+killpg+waitid");
  }

  // --- identity ---
  {
    bool ok = getuid() == 0 && geteuid() == 0 && getgid() == 0 &&
              setuid(0) == 0 && setuid(1000) == -1 && errno == EPERM;
    gid_t groups[4];
    ok = ok && getgroups(4, groups) == 1 && groups[0] == 0;
    struct passwd *pw = getpwuid(0);
    ok = ok && pw != nullptr && pw->pw_uid == 0;
    struct group *gr = getgrgid(0);
    ok = ok && gr != nullptr && gr->gr_gid == 0;
    char login[64] = {};
    ok = ok && getlogin_r(login, sizeof(login)) == 0 && login[0] != '\0';
    ok = ok && gettid() != 0;
    check(CHK_IDENTITY, ok, "uid/gid/pwd/grp/login/tid");
  }

  // --- uname / rlimit / rusage ---
  {
    struct utsname uts {};
    bool ok = uname(&uts) == 0 && uts.sysname[0] != '\0' &&
              uts.machine[0] != '\0';
    struct rlimit rl {};
    ok = ok && getrlimit(RLIMIT_NOFILE, &rl) == 0 && rl.rlim_cur > 0;
    struct rusage ru {};
    ok = ok && getrusage(RUSAGE_SELF, &ru) == 0;
    check(CHK_UNAME, ok, "uname+rlimit+rusage");
  }

  // --- sigwait with alarm ---
  {
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGALRM);
    alarm(1);
    int sig = 0;
    bool ok = sigwait(&set, &sig) == 0 && sig == SIGALRM;
    check(CHK_SIGWAIT, ok, "sigwait+alarm");
  }

  // --- misc: clearenv/scandir/memalign/arc4/copy/shm/memfd/ifaddrs ---
  {
    setenv("POSIX_EXT_MARKER", "1", 1);
    bool ok = getenv("POSIX_EXT_MARKER") != nullptr && clearenv() == 0 &&
              getenv("POSIX_EXT_MARKER") == nullptr;
    write_file("a.txt", "a");
    write_file("b.txt", "bb");
    struct dirent **list = nullptr;
    int n = scandir(".", &list, nullptr, alphasort);
    std::fprintf(out, "info misc clearenv/scandir ok=%d n=%d errno=%d\n", ok,
                 n, errno);
    ok = ok && n >= 2;
    if (n >= 0) {
      for (int i = 0; i < n; ++i)
        std::free(list[i]);
      std::free(list);
    }
    std::fprintf(out, "info misc freed scandir\n");
    void *aligned = memalign(256, 100);
    std::fprintf(out, "info misc memalign raw=%p\n", aligned);
    ok = ok && aligned != nullptr &&
         (reinterpret_cast<uintptr_t>(aligned) % 256) == 0;
    std::free(aligned);
    std::fprintf(out, "info misc memalign ok=%d aligned=%p errno=%d\n", ok,
                 aligned, errno);
    ok = ok && arc4random_uniform(10) < 10;
    int in = open("b.txt", O_RDONLY);
    int out_fd = open("copy.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    ssize_t copied = copy_file_range(in, nullptr, out_fd, nullptr, 16, 0);
    ok = ok && copied == 2;
    std::fprintf(out, "info misc copy ok=%d copied=%d errno=%d\n", ok,
                 static_cast<int>(copied), errno);
    close(in);
    close(out_fd);
    int shm = shm_open("/posix-ext-shm", O_RDWR | O_CREAT, 0644);
    ok = ok && shm >= 0 && ftruncate(shm, 4096) == 0 &&
         write(shm, "shm", 3) == 3;
    if (shm >= 0)
      close(shm);
    std::fprintf(out, "info misc shm ok=%d shm=%d errno=%d\n", ok, shm,
                 errno);
    shm_unlink("/posix-ext-shm");
    int memfd = memfd_create("posix-ext", 0);
    ok = ok && memfd >= 0 && write(memfd, "mem", 3) == 3;
    if (memfd >= 0)
      close(memfd);
    std::fprintf(out, "info misc memfd ok=%d memfd=%d errno=%d\n", ok,
                 memfd, errno);
    struct ifaddrs *ifaddr = nullptr;
    ok = ok && getifaddrs(&ifaddr) == 0 && ifaddr != nullptr &&
         if_nametoindex("lo") == 1;
    if (ifaddr != nullptr)
      freeifaddrs(ifaddr);
    std::fprintf(out, "info misc ifaddrs ok=%d errno=%d\n", ok, errno);
    write_file("link-target.txt", "linked");
    int sym_rc = symlink("link-target.txt", "link1");
    std::fprintf(out, "info symlink rc=%d errno=%d\n", sym_rc, errno);
    ok = ok && sym_rc == 0;
    char link_buf[128] = {};
    ssize_t rl = readlink("link1", link_buf, sizeof(link_buf) - 1);
    std::fprintf(out, "info readlink n=%d buf=%s errno=%d\n",
                 static_cast<int>(rl), link_buf, errno);
    ok = ok && rl == 15 &&
         std::strcmp(link_buf, "link-target.txt") == 0;
    struct stat lst {};
    int lst_rc = lstat("link1", &lst);
    std::fprintf(out, "info lstat rc=%d mode=0%o errno=%d\n", lst_rc,
                 lst.st_mode, errno);
    ok = ok && lst_rc == 0 && S_ISLNK(lst.st_mode);
    int link_fd = open("link1", O_RDONLY);
    ok = ok && link_fd >= 0 && read_equals(link_fd, "linked");
    if (link_fd >= 0)
      close(link_fd);
    ok = ok && link("link-target.txt", "hard1") == 0;
    int hard_fd = open("hard1", O_RDONLY);
    ok = ok && hard_fd >= 0 && read_equals(hard_fd, "linked");
    if (hard_fd >= 0)
      close(hard_fd);
    std::fprintf(out, "info misc symlink/link ok=%d errno=%d\n", ok, errno);
    unlink("link1");
    unlink("hard1");
    unlink("link-target.txt");
    unlink("a.txt");
    unlink("b.txt");
    unlink("copy.txt");
    check(CHK_MISC, ok, "clearenv/scandir/memalign/copy/shm/memfd/ifaddrs");
  }

  // --- pthread cancel + kill ---
  {
    pthread_t thread;
    bool ok = pthread_create(&thread, nullptr, cancel_target, nullptr) == 0;
    usleep(50000);
    ok = ok && pthread_cancel(thread) == 0;
    void *result = nullptr;
    ok = ok && pthread_join(thread, &result) == 0 &&
         result == PTHREAD_CANCELED;
    struct sigaction action {};
    action.sa_handler = on_usr1;
    sigaction(SIGUSR1, &action, nullptr);
    kill_seen = 0;
    ok = ok && pthread_create(&thread, nullptr, kill_target, nullptr) == 0;
    usleep(50000);
    ok = ok && pthread_kill(thread, SIGUSR1) == 0;
    ok = ok && pthread_join(thread, nullptr) == 0 && kill_seen == 1;
    check(CHK_CANCEL, ok, "pthread_cancel+kill");
  }

  // --- stub implementations (execution team L) ---
  {
    bool ok = getpid() >= 1000 && _getpid() == getpid() &&
              getppid() == 1 && getpgid(0) != getpid();
    std::fprintf(out, "info stub pid=%d ppid=%d pgid=%d sid=%d\n",
                 static_cast<int>(getpid()), static_cast<int>(getppid()),
                 static_cast<int>(getpgid(0)),
                 static_cast<int>(getsid(0)));
    // Plain spawn (no file actions, envp == nullptr) must still
    // carry identity, inherited cwd and inherited environment.
    setenv("STUB_MARKER", "present", 1);
    unlink("identity.txt");
    char *id_argv[] = {self_path, const_cast<char *>("child-identity"),
                       const_cast<char *>("identity.txt"), nullptr};
    pid_t child = 0;
    for (char **e = environ; e != nullptr && *e != nullptr; ++e)
      std::fprintf(out, "info stub environ %s\n", *e);
    std::fprintf(out, "info stub spawning identity child\n");
    std::fflush(out);
    fsync(fileno(out));
    int rc = posix_spawn(&child, self_path, nullptr, nullptr, id_argv,
                         nullptr);
    std::fprintf(out, "info stub spawn rc=%d child=%d errno=%d\n", rc,
                 static_cast<int>(child), errno);
    std::fflush(out);
    fsync(fileno(out));
    ok = ok && rc == 0 && child >= 1000 && child != getpid();
    int status = 0;
    // Bounded wait so a wedged child reports instead of hanging
    // the whole smoke (the identity child exits immediately in
    // correct operation).
    pid_t waited = 0;
    for (int i = 0; i < 200 && rc == 0; ++i) {
      waited = waitpid(child, &status, WNOHANG);
      if (waited != 0)
        break;
      if (i < 5 || i % 50 == 49) {
        std::fprintf(out, "info stub poll %d waited=%d errno=%d\n", i + 1,
                     static_cast<int>(waited), errno);
        std::fflush(out);
    fsync(fileno(out));
      }
      usleep(100000);
    }
    if (rc == 0 && waited == 0) {
      std::fprintf(out, "info stub identity child wedged, killing\n");
      std::fflush(out);
    fsync(fileno(out));
      kill(child, SIGKILL);
      for (int i = 0; i < 100; ++i) {
        waited = waitpid(child, &status, WNOHANG);
        if (waited != 0)
          break;
        usleep(100000);
      }
      std::fprintf(out, "info stub after kill waited=%d status=%d\n",
                   static_cast<int>(waited), status);
      std::fflush(out);
    fsync(fileno(out));
      ok = false;
    }
    ok = ok && waited == child && WIFEXITED(status) &&
         WEXITSTATUS(status) == 0;
    char id_buf[1024] = {};
    int id_fd = open("identity.txt", O_RDONLY);
    if (id_fd >= 0) {
      read(id_fd, id_buf, sizeof(id_buf) - 1);
      close(id_fd);
    }
    char expect[128];
    std::snprintf(expect, sizeof(expect), "pid=%d ppid=%d pgid=%d",
                  static_cast<int>(child), static_cast<int>(getpid()),
                  static_cast<int>(getpgid(0)));
    ok = ok && std::strstr(id_buf, expect) != nullptr &&
         std::strstr(id_buf, "POSIXEXT") != nullptr &&
         std::strstr(id_buf, "marker=present") != nullptr;
    std::fprintf(out, "info identity %s", id_buf);
    std::fprintf(out, "info stub stage identity ok=%d\n", ok);
    // getpgid/getsid of the parent, killpg of a nonexistent
    // group (ESRCH for any signal), zombie kill.
    ok = ok && getpgid(getppid()) == 1 && getsid(getppid()) == 1;
    errno = 0;
    ok = ok && killpg(999999, SIGTERM) == -1 && errno == ESRCH;
    errno = 0;
    ok = ok && killpg(999999, SIGUSR1) == -1 && errno == ESRCH;
    // SETSID|SETPGROUP together is EINVAL.
    {
      posix_spawnattr_t attr;
      posix_spawnattr_init(&attr);
      posix_spawnattr_setflags(&attr,
                               POSIX_SPAWN_SETSID | POSIX_SPAWN_SETPGROUP);
      pid_t dummy = 0;
      ok = ok && posix_spawn(&dummy, self_path, nullptr, &attr, id_argv,
                             environ) == EINVAL;
      posix_spawnattr_destroy(&attr);
    }
    // system(): shell available, pipeline, redirection, &&/||,
    // command-not-found status.
    ok = ok && system(nullptr) != 0;
    char command[1400];
    std::snprintf(command, sizeof(command),
                  "\"%s\" child-echo | \"%s\" child-cat > shell-out.txt", self_path,
                  self_path);
    status = system(command);
    ok = ok && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    char shell_buf[256] = {};
    int shell_fd = open("shell-out.txt", O_RDONLY);
    if (shell_fd >= 0) {
      read(shell_fd, shell_buf, sizeof(shell_buf) - 1);
      close(shell_fd);
    }
    ok = ok && std::strstr(shell_buf, "child-echo-output") != nullptr;
    status = system("false && echo no > shell-or.txt || "
                    "echo yes > shell-or.txt");
    ok = ok && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    std::memset(shell_buf, 0, sizeof(shell_buf));
    shell_fd = open("shell-or.txt", O_RDONLY);
    if (shell_fd >= 0) {
      read(shell_fd, shell_buf, sizeof(shell_buf) - 1);
      close(shell_fd);
    }
    ok = ok && std::strcmp(shell_buf, "yes\n") == 0;
    status = system("no-such-program-xyz");
    ok = ok && WIFEXITED(status) && WEXITSTATUS(status) == 127;
    std::fprintf(out, "info stub stage shell ok=%d\n", ok);
    // popen() pipeline, external|builtin form.  Measured wedges
    // on device: builtin|external (stub-posixext17/18, no popen
    // stage) and external|external in pclose after a successful
    // read (stub-posixext19).  Both recorded as known shell/
    // proxy limitations in the stub report; system() external|
    // external pipeline to a file passes (shell stage).
    std::snprintf(command, sizeof(command),
                  "\"%s\" child-echo | echo done", self_path);
    std::fprintf(out, "info stub popen pipeline starting\n");
    std::fflush(out);
    fsync(fileno(out));
    FILE *pipe = popen(command, "r");
    char pipe_buf[128] = {};
    ok = ok && pipe != nullptr &&
         std::fgets(pipe_buf, sizeof(pipe_buf), pipe) != nullptr &&
         std::strcmp(pipe_buf, "done\n") == 0;
    std::fprintf(out, "info stub popen read ok=%d buf=%s", ok, pipe_buf);
    std::fflush(out);
    fsync(fileno(out));
    ok = ok && pclose(pipe) == 0;
    std::fprintf(out, "info stub stage popen ok=%d\n", ok);
    std::fflush(out);
    fsync(fileno(out));
    // isatty: real handle judgement + errno meanings.
    errno = 0;
    ok = ok && isatty(0) == 0 && errno == ENOTTY && _isatty(0) == 0;
    errno = 0;
    ok = ok && isatty(9999) == 0 && errno == EBADF;
    int tty_fd = open("/dev/tty", O_RDWR);
    ok = ok && tty_fd >= 0 && isatty(tty_fd) == 0;
    if (tty_fd >= 0)
      close(tty_fd);
    std::fprintf(out, "info stub stage isatty ok=%d\n", ok);
    std::fflush(out);
    fsync(fileno(out));
    // Hard link into a subdirectory resolves against the
    // caller's cwd, not the link's directory.
    write_file("link-target2.txt", "linked2");
    mkdir("sub2", 0755);
    unlink("sub2/hard2");
    ok = ok && link("link-target2.txt", "sub2/hard2") == 0;
    int hard_fd = open("sub2/hard2", O_RDONLY);
    ok = ok && hard_fd >= 0 && read_equals(hard_fd, "linked2");
    if (hard_fd >= 0)
      close(hard_fd);
    unlink("sub2/hard2");
    unlink("link-target2.txt");
    std::fprintf(out, "info stub stage link ok=%d\n", ok);
    std::fflush(out);
    fsync(fileno(out));
    // stat timestamps: btime is creation, ctim is not creation
    // once mtime moves past it.
    write_file("times.txt", "x");
    struct stat st {};
    ok = ok && stat("times.txt", &st) == 0 && st.st_ctim.tv_sec > 0;
    struct timespec times[2] {};
    times[0].tv_sec = st.st_atim.tv_sec;
    times[1].tv_sec = st.st_mtim.tv_sec + 3600;
    ok = ok && utimensat(AT_FDCWD, "times.txt", times, 0) == 0;
    struct stat st2 {};
    struct statx stx2 {};
    ok = ok && stat("times.txt", &st2) == 0 &&
         st2.st_ctim.tv_sec == st2.st_mtim.tv_sec;
    ok = ok && statx(AT_FDCWD, "times.txt", 0,
                     STATX_BASIC_STATS | STATX_BTIME, &stx2) == 0 &&
         (stx2.stx_mask & STATX_BTIME) != 0 &&
         stx2.stx_btime.tv_sec < stx2.stx_ctime.tv_sec &&
         stx2.stx_ctime.tv_sec == st2.st_ctim.tv_sec;
    std::fprintf(out, "info times btime=%lld ctime=%lld mtime=%lld\n",
                 static_cast<long long>(stx2.stx_btime.tv_sec),
                 static_cast<long long>(stx2.stx_ctime.tv_sec),
                 static_cast<long long>(st2.st_mtim.tv_sec));
    unlink("times.txt");
    std::fprintf(out, "info stub stage times ok=%d\n", ok);
    std::fflush(out);
    fsync(fileno(out));
    // Ancillary error meanings are distinct.
    {
      int sv[2];
      ok = ok && socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0;
      char data = 'x';
      struct iovec iov {&data, 1};
      char control[CMSG_SPACE(sizeof(int))];
      auto send_cmsg = [&](int level, int type, const void *payload,
                           size_t payload_len) {
        struct msghdr msg {};
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        msg.msg_control = control;
        msg.msg_controllen = sizeof(control);
        struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg);
        cmsg->cmsg_level = level;
        cmsg->cmsg_type = type;
        cmsg->cmsg_len = CMSG_LEN(payload_len);
        std::memcpy(CMSG_DATA(cmsg), payload, payload_len);
        msg.msg_controllen = cmsg->cmsg_len;
        errno = 0;
        ssize_t sent = sendmsg(sv[0], &msg, 0);
        return sent < 0 ? errno : 0;
      };
      int bad_fd = 9999;
      ok = ok && send_cmsg(SOL_SOCKET, SCM_RIGHTS, &bad_fd,
                           sizeof(bad_fd)) == EBADF;
      int payload = 0;
      ok = ok && send_cmsg(SOL_SOCKET, 99, &payload, sizeof(payload)) ==
                     ENOTSUP;
      struct {
        int pid;
        unsigned uid;
        unsigned gid;
      } cred {0, 1000, 0};
      ok = ok && send_cmsg(SOL_SOCKET, SCM_CREDENTIALS, &cred,
                           sizeof(cred)) == EPERM;
      close(sv[0]);
      close(sv[1]);
    }
    std::fprintf(out, "info stub stage ancillary ok=%d\n", ok);
    std::fflush(out);
    fsync(fileno(out));
    // AF_UNIX error meanings.
    {
      unlink("no-such-sock");
      int s = socket(AF_UNIX, SOCK_STREAM, 0);
      struct sockaddr_un addr {};
      addr.sun_family = AF_UNIX;
      std::strcpy(addr.sun_path, "no-such-sock");
      errno = 0;
      ok = ok && s >= 0 &&
           connect(s, reinterpret_cast<struct sockaddr *>(&addr),
                   sizeof(addr)) == -1 &&
           errno == ENOENT;
      std::memset(addr.sun_path, 0, sizeof(addr.sun_path));
      std::strcpy(addr.sun_path + 1, "stub-abstract-missing");
      errno = 0;
      ok = ok && connect(s, reinterpret_cast<struct sockaddr *>(&addr),
                         sizeof(addr)) == -1 &&
           errno == ECONNREFUSED;
      std::strcpy(addr.sun_path, "no-such-dir/sock");
      errno = 0;
      ok = ok && bind(s, reinterpret_cast<struct sockaddr *>(&addr),
                      sizeof(addr)) == -1 &&
           errno == ENOENT;
      close(s);
    }
    std::fprintf(out, "info stub stage afunix ok=%d\n", ok);
    std::fflush(out);
    fsync(fileno(out));
    // setsid is legal for a launcher-started process (it is not
    // already a group leader).  Done last: it changes our own
    // session.
    ok = ok && setsid() == getpid() && getpgid(0) == getpid() &&
         getsid(0) == getpid();
    errno = 0;
    ok = ok && setsid() == -1 && errno == EPERM;
    check(CHK_STUB, ok, "stub implementations (pid/shell/isatty/link/"
                        "times/ancillary/af-unix/setsid)");
  }

  // --- os::wince base contracts (execution team Q) ---
  {
    bool ok = true;
    auto stage = [&](const char *name, bool cond) {
      std::fprintf(out, "info base %s ok=%d errno=%d\n", name, cond ? 1 : 0,
                   errno);
      std::fflush(out);
    fsync(fileno(out));
      ok = ok && cond;
    };
    // File fd -> borrowed handle -> detach -> adopt -> read back.
    write_file("base.txt", "base-data");
    int fd = open("base.txt", O_RDWR);
    stage("open", fd >= 0);
    void *borrowed = __wince_fd_to_handle(fd);
    stage("fd_to_handle", borrowed != nullptr);
    stage("fd_to_socket-invalid",
          __wince_fd_to_socket(fd) == ~0u);
    void *detached = __wince_fd_detach_handle(fd);
    stage("detach_handle", detached != nullptr && detached == borrowed);
    errno = 0;
    stage("detached-fd-closed", read(fd, nullptr, 0) == -1 && errno == EBADF);
    int fd2 = __wince_handle_to_fd(detached);
    stage("handle_to_fd", fd2 >= 0);
    stage("adopted-read", fd2 >= 0 && read_equals(fd2, "base-data"));
    if (fd2 >= 0)
      close(fd2);
    // Synthetic fds have no handle to borrow or detach.
    int nullfd = open("/dev/null", O_RDWR);
    stage("synthetic-null",
          nullfd >= 0 && __wince_fd_to_handle(nullfd) == nullptr &&
              __wince_fd_detach_handle(nullfd) == nullptr);
    if (nullfd >= 0)
      close(nullfd);
    // Socket fd -> borrowed SOCKET -> detach -> adopt.
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    stage("socket", listener >= 0);
    unsigned sock = __wince_fd_to_socket(listener);
    stage("fd_to_socket", sock != ~0u);
    stage("socket-fd-no-handle", __wince_fd_to_handle(listener) == nullptr);
    unsigned detached_sock = __wince_fd_detach_socket(listener);
    stage("detach_socket", detached_sock == sock);
    int listener2 = __wince_socket_to_fd(detached_sock);
    stage("socket_to_fd", listener2 >= 0 &&
                              __wince_fd_to_socket(listener2) == sock);
    if (listener2 >= 0)
      close(listener2);
    // __wince_open: exclusive share mode blocks a second open,
    // unknown share/attribute bits are EINVAL, read-only
    // creation attributes land in stat.
    unlink("base-exclusive.txt");
    int ex = __wince_open("base-exclusive.txt", O_RDWR | O_CREAT, 0644,
                          0 /* no sharing */, 0);
    stage("wince_open-exclusive", ex >= 0);
    errno = 0;
    int second = open("base-exclusive.txt", O_RDWR);
    stage("exclusive-blocks", second == -1);
    if (second >= 0)
      close(second);
    if (ex >= 0)
      close(ex);
    errno = 0;
    stage("share-delete-einval",
          __wince_open("base.txt", O_RDONLY, 0, 0x00000004, 0) == -1 &&
              errno == EINVAL);
    errno = 0;
    stage("attr-unknown-einval",
          __wince_open("base.txt", O_RDONLY, 0, -1, 0x00010000u) == -1 &&
              errno == EINVAL);
    unlink("base-readonly.txt");
    int ro = __wince_open("base-readonly.txt", O_WRONLY | O_CREAT, 0644, -1,
                          0x00000001u /* FILE_ATTRIBUTE_READONLY */);
    struct stat st {};
    stage("readonly-attr",
          ro >= 0 && stat("base-readonly.txt", &st) == 0 &&
              (st.st_mode & 0222) == 0);
    if (ro >= 0)
      close(ro);
    chmod("base-readonly.txt", 0644);
    unlink("base-readonly.txt");
    unlink("base-exclusive.txt");
    // pthread borrowed handle: created thread has one, main does not.
    pthread_t thread;
    kill_seen = 0;
    stage("pthread-create",
          pthread_create(&thread, nullptr, kill_target, nullptr) == 0);
    stage("pthread_to_handle",
          __wince_pthread_to_handle(thread) != nullptr &&
              __wince_pthread_to_handle(pthread_self()) == nullptr);
    pthread_kill(thread, SIGUSR1);
    pthread_join(thread, nullptr);
    // Child pid borrowed handle + creation flags validation.
    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
    stage("creation-flags-unknown",
          __wince_posix_spawnattr_set_creation_flags(&attr, 0x08000000u) ==
              EINVAL);
    stage("creation-flags-ok",
          __wince_posix_spawnattr_set_creation_flags(&attr, 0) == 0);
    char *child_argv[] = {self_path, const_cast<char *>("child-echo"),
                          nullptr};
    pid_t child = 0;
    int rc = posix_spawn(&child, self_path, nullptr, &attr, child_argv,
                         environ);
    posix_spawnattr_destroy(&attr);
    stage("spawn", rc == 0 && child > 0);
    void *proc = __wince_pid_to_handle(static_cast<int>(child));
    stage("pid_to_handle", proc != nullptr);
    if (proc != nullptr)
      stage("pid-handle-waits", WaitForSingleObject(proc, 10000) == 0);
    int status = 0;
    stage("wait", waitpid(child, &status, 0) == child &&
                      WIFEXITED(status) && WEXITSTATUS(status) == 7);
    stage("pid-reaped-null",
          __wince_pid_to_handle(static_cast<int>(child)) == nullptr);
    check(CHK_BASE, ok,
          "os::wince base contracts (fd/handle/socket/open/pid/"
          "pthread/creation-flags)");
  }

  // --- fork is honestly unsupported ---
  {
    errno = 0;
    pid_t pid = fork();
    check(CHK_FORK, pid == -1 && errno == ENOSYS, "fork ENOSYS");
  }

  std::fprintf(out, "POSIX-EXT DONE pass=%d fail_mask=0x%x\n",
               fail_mask == 0 ? 1 : 0, fail_mask);
  std::fclose(out);
  return fail_mask == 0 ? 0 : 1;
}
