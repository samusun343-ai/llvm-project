/*===-- libc_l5_llvm.c - LLVM libc stage L5 check ---------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 *===----------------------------------------------------------------------===//
 *
 * Migration stage L5 self-check (design/libc-migration.md,
 * design/socket.md): the BSD socket surface over ws2.dll --
 * loopback TCP echo (accept thread, send/recv, read/write,
 * sendmsg/recvmsg, shutdown/EOF), UDP, socketpair/pipe fd
 * integration (dup, fcntl O_NONBLOCK, ioctl FIONREAD),
 * select/pselect/poll/ppoll including the >64-socket chunk
 * polling path, locally enforced SO_RCVTIMEO/SO_SNDTIMEO (CE ws2
 * rejects both options), getaddrinfo/getnameinfo/hostent/servent,
 * inet text conversion, and error paths.  Linked against LLVM
 * libc + libm only (build-libc-l5-llvm.sh); libc-min is not
 * linked.  External connectivity is not tested: loopback only,
 * and every socket gets a 5-second timeout so a dead loopback
 * fails instead of hanging.
 *
 * The result file \Storage Card\RESULT-LIBC-L5-LLVM.TXT ends with
 *   LIBC-L5-LLVM DONE pass=<0|1> fail_mask=0x<hex>
 * written by the first-registered atexit handler.  Per-stage
 * marker lines carry rc/errno captured immediately after the
 * call they describe.
 *===----------------------------------------------------------------------===*/

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

/* MSVC name, declared by the sysroot <io.h> extension header
 * (not part of the generated headers this sample compiles
 * against); declared here to exercise the entrypoint. */
int _pipe(int pipefd[2], unsigned int psize, int mode);

static const char result_path[] = "\\Storage Card\\RESULT-LIBC-L5-LLVM.TXT";

enum {
  CHK_TCP = 1u << 0,
  CHK_UDP = 1u << 1,
  CHK_FD = 1u << 2,
  CHK_SELECT_POLL = 1u << 3,
  CHK_TIMEOUT_OPTS = 1u << 4,
  CHK_NETDB = 1u << 5,
  CHK_INET = 1u << 6,
  CHK_ERRORS = 1u << 7,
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

static void atexit_trailer(void) {
  char line[64];
  snprintf(line, sizeof(line), "LIBC-L5-LLVM DONE pass=%d fail_mask=0x%x\n",
           fail_mask == 0 ? 1 : 0, fail_mask);
  append_line(line);
}

static void stage(const char *name, long rc) {
  int saved = errno;
  char line[128];
  snprintf(line, sizeof(line), "LIBC-L5-LLVM stage %s rc=%ld errno=%d\n",
           name, rc, saved);
  append_line(line);
  errno = saved;
}

static int set_timeouts(int fd, long sec) {
  struct timeval tv;
  tv.tv_sec = sec;
  tv.tv_usec = 0;
  if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) != 0)
    return -1;
  if (setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) != 0)
    return -1;
  return 0;
}

static int bind_loopback(int fd, struct sockaddr_in *addr_out) {
  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = 0;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0)
    return -1;
  socklen_t len = sizeof(addr);
  if (getsockname(fd, (struct sockaddr *)&addr, &len) != 0)
    return -1;
  if (addr_out != NULL)
    *addr_out = addr;
  return 0;
}

/* --- TCP loopback echo --- */

struct accept_ctx {
  int listener;
  int accepted;
  int err;
};

static void *accept_thread(void *arg) {
  struct accept_ctx *ctx = (struct accept_ctx *)arg;
  struct sockaddr_in peer;
  socklen_t len = sizeof(peer);
  ctx->accepted = accept(ctx->listener, (struct sockaddr *)&peer, &len);
  ctx->err = errno;
  return NULL;
}

static int check_tcp(void) {
  int listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  stage("tcp-socket", listener);
  if (listener < 0)
    return -1;
  struct sockaddr_in addr;
  int ok = set_timeouts(listener, 5) == 0 &&
           bind_loopback(listener, &addr) == 0 && addr.sin_port != 0 &&
           listen(listener, 4) == 0;
  stage("tcp-bind-listen", ok ? 0 : -1);
  if (!ok) {
    close(listener);
    return -1;
  }
  struct accept_ctx ctx = {listener, -1, 0};
  pthread_t th;
  if (pthread_create(&th, NULL, accept_thread, &ctx) != 0) {
    close(listener);
    return -1;
  }
  int client = socket(AF_INET, SOCK_STREAM, 0);
  ok = client >= 0 && set_timeouts(client, 5) == 0 &&
       connect(client, (struct sockaddr *)&addr, sizeof(addr)) == 0;
  stage("tcp-connect", ok ? 0 : -1);
  pthread_join(th, NULL);
  int server = ctx.accepted;
  stage("tcp-accept", server);
  if (!ok || server < 0) {
    if (client >= 0)
      close(client);
    if (server >= 0)
      close(server);
    close(listener);
    return -1;
  }
  ok = set_timeouts(server, 5) == 0;
  /* send/recv round trip */
  char buf[64];
  ok = ok && send(client, "hello", 5, 0) == 5 &&
       recv(server, buf, sizeof(buf), 0) == 5 && memcmp(buf, "hello", 5) == 0;
  /* read/write on socket fds */
  ok = ok && write(server, "world!", 6) == 6 &&
       read(client, buf, sizeof(buf)) == 6 && memcmp(buf, "world!", 6) == 0;
  /* sendmsg/recvmsg gather/scatter */
  struct iovec iov_out[2] = {{(void *)"ab", 2}, {(void *)"cd", 2}};
  struct msghdr msg_out;
  memset(&msg_out, 0, sizeof(msg_out));
  msg_out.msg_iov = iov_out;
  msg_out.msg_iovlen = 2;
  char part1[2], part2[2];
  struct iovec iov_in[2] = {{part1, 2}, {part2, 2}};
  struct msghdr msg_in;
  memset(&msg_in, 0, sizeof(msg_in));
  msg_in.msg_iov = iov_in;
  msg_in.msg_iovlen = 2;
  ok = ok && sendmsg(client, &msg_out, 0) == 4 &&
       recvmsg(server, &msg_in, 0) == 4 && memcmp(part1, "ab", 2) == 0 &&
       memcmp(part2, "cd", 2) == 0;
  /* getpeername sees the loopback peer */
  struct sockaddr_in peer;
  socklen_t peer_len = sizeof(peer);
  ok = ok && getpeername(client, (struct sockaddr *)&peer, &peer_len) == 0 &&
       peer.sin_family == AF_INET &&
       peer.sin_addr.s_addr == htonl(INADDR_LOOPBACK);
  /* shutdown(WR) -> EOF on the peer */
  ok = ok && shutdown(client, SHUT_WR) == 0 &&
       recv(server, buf, sizeof(buf), 0) == 0;
  stage("tcp-echo", ok ? 0 : -1);
  close(client);
  close(server);
  close(listener);
  return ok ? 0 : -1;
}

/* --- UDP loopback --- */

static int check_udp(void) {
  int a = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  int b = socket(AF_INET, SOCK_DGRAM, 0);
  if (a < 0 || b < 0) {
    stage("udp-socket", -1);
    if (a >= 0)
      close(a);
    if (b >= 0)
      close(b);
    return -1;
  }
  struct sockaddr_in addr_a, addr_b;
  int ok = set_timeouts(a, 5) == 0 && set_timeouts(b, 5) == 0 &&
           bind_loopback(a, &addr_a) == 0 &&
           bind_loopback(b, &addr_b) == 0;
  char buf[64];
  struct sockaddr_in from;
  socklen_t from_len = sizeof(from);
  ok = ok && sendto(a, "ping", 4, 0, (struct sockaddr *)&addr_b,
                    sizeof(addr_b)) == 4 &&
       recvfrom(b, buf, sizeof(buf), 0, (struct sockaddr *)&from,
                &from_len) == 4 &&
       memcmp(buf, "ping", 4) == 0 && from.sin_port == addr_a.sin_port;
  /* connected UDP: send/recv without addresses */
  ok = ok && connect(b, (struct sockaddr *)&addr_a, sizeof(addr_a)) == 0 &&
       send(b, "pong", 4, 0) == 4 && recv(a, buf, sizeof(buf), 0) == 4 &&
       memcmp(buf, "pong", 4) == 0;
  stage("udp", ok ? 0 : -1);
  close(a);
  close(b);
  return ok ? 0 : -1;
}

/* --- socketpair / pipe fd integration --- */

static int check_fd(void) {
  int sv[2];
  int ok = socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0;
  stage("fd-step", ok ? 0 : -1);
  stage("socketpair", ok ? 0 : -1);
  if (!ok)
    return -1;
  char buf[64];
  ok = set_timeouts(sv[0], 5) == 0 && set_timeouts(sv[1], 5) == 0 &&
       write(sv[0], "pair", 4) == 4 && read(sv[1], buf, sizeof(buf)) == 4 &&
       memcmp(buf, "pair", 4) == 0;
  /* dup shares the socket; closing the original keeps it open */
  int dupfd = dup(sv[0]);
  ok = ok && dupfd >= 0;
  stage("fd-step", ok ? 0 : -1);
  if (dupfd >= 0) {
    close(sv[0]);
    ok = ok && write(dupfd, "dup", 3) == 3 &&
         read(sv[1], buf, sizeof(buf)) == 3 && memcmp(buf, "dup", 3) == 0;
    /* FIONREAD reports the queued bytes.  socketpair is a
     * loopback TCP pair, so delivery is asynchronous: wait for
     * readability before asking how many bytes are queued
     * (an immediate ioctl races the ws2 stack and can see 0). */
    ok = ok && write(sv[1], "12345", 5) == 5;
    stage("fd-step", ok ? 0 : -1);
    struct pollfd pfd;
    pfd.fd = dupfd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    ok = ok && poll(&pfd, 1, 5000) == 1 && (pfd.revents & POLLIN) != 0;
    int avail = -1;
    ok = ok && ioctl(dupfd, FIONREAD, &avail) == 0 && avail == 5 &&
         read(dupfd, buf, sizeof(buf)) == 5;
    stage("fionread-avail", avail);
    /* O_NONBLOCK via fcntl: empty read is EAGAIN */
    int flags = fcntl(dupfd, F_GETFL, 0);
    ok = ok && flags >= 0 && fcntl(dupfd, F_SETFL, flags | O_NONBLOCK) == 0;
    stage("fd-step", ok ? 0 : -1);
    errno = 0;
    ok = ok && read(dupfd, buf, sizeof(buf)) == -1 && errno == EAGAIN;
    stage("fd-step", ok ? 0 : -1);
    ok = ok && fcntl(dupfd, F_SETFL, flags) == 0;
    stage("fd-step", ok ? 0 : -1);
    close(dupfd);
  } else {
    close(sv[0]);
  }
  /* EOF after the last dup closes */
  ok = ok && read(sv[1], buf, sizeof(buf)) == 0;
  stage("fd-step", ok ? 0 : -1);
  close(sv[1]);

  int p[2];
  ok = ok && pipe(p) == 0;
  stage("fd-step", ok ? 0 : -1);
  if (ok) {
    ok = write(p[1], "pipe", 4) == 4 && read(p[0], buf, sizeof(buf)) == 4 &&
         memcmp(buf, "pipe", 4) == 0;
    close(p[0]);
    close(p[1]);
  }
  int p2[2];
  ok = ok && pipe2(p2, O_NONBLOCK) == 0;
  stage("fd-step", ok ? 0 : -1);
  if (ok) {
    errno = 0;
    ok = read(p2[0], buf, sizeof(buf)) == -1 && errno == EAGAIN;
    stage("fd-step", ok ? 0 : -1);
    close(p2[0]);
    close(p2[1]);
  }
  int p3[2];
  ok = ok && _pipe(p3, 4096, 0) == 0;
  stage("fd-step", ok ? 0 : -1);
  if (ok) {
    close(p3[0]);
    close(p3[1]);
  }
  stage("fd", ok ? 0 : -1);
  return ok ? 0 : -1;
}

/* --- select / poll --- */

static int check_select_poll(void) {
  int sv[2];
  if (socketpair(AF_INET, SOCK_STREAM, 0, sv) != 0) {
    stage("select-socketpair", -1);
    return -1;
  }
  set_timeouts(sv[0], 5);
  set_timeouts(sv[1], 5);
  int ok = 1;
  /* not ready: zero-timeout select/poll return 0 */
  fd_set rfds;
  FD_ZERO(&rfds);
  FD_SET(sv[1], &rfds);
  struct timeval zero = {0, 0};
  ok = ok && select(sv[1] + 1, &rfds, NULL, NULL, &zero) == 0 &&
       !FD_ISSET(sv[1], &rfds);
  struct pollfd pfd = {sv[1], POLLIN, 0};
  ok = ok && poll(&pfd, 1, 0) == 0 && pfd.revents == 0;
  /* ready after a write: select, pselect, poll, ppoll all see it */
  ok = ok && write(sv[0], "x", 1) == 1;
  FD_ZERO(&rfds);
  FD_SET(sv[1], &rfds);
  struct timeval tv = {5, 0};
  ok = ok && select(sv[1] + 1, &rfds, NULL, NULL, &tv) == 1 &&
       FD_ISSET(sv[1], &rfds);
  struct timespec ts = {5, 0};
  FD_ZERO(&rfds);
  FD_SET(sv[1], &rfds);
  ok = ok && pselect(sv[1] + 1, &rfds, NULL, NULL, &ts, NULL) == 1;
  pfd.revents = 0;
  ok = ok && poll(&pfd, 1, 5000) == 1 && (pfd.revents & POLLIN) != 0;
  pfd.revents = 0;
  ok = ok && ppoll(&pfd, 1, &ts, NULL) == 1 && (pfd.revents & POLLIN) != 0;
  char c;
  ok = ok && read(sv[1], &c, 1) == 1 && c == 'x';
  /* regular file is always ready */
  FILE *f = fopen(result_path, "a");
  ok = ok && f != NULL;
  if (f != NULL) {
    int ffd = fileno(f);
    FD_ZERO(&rfds);
    FD_SET(ffd, &rfds);
    struct timeval zero2 = {0, 0};
    ok = ok && select(ffd + 1, &rfds, NULL, NULL, &zero2) >= 1 &&
         FD_ISSET(ffd, &rfds);
    fclose(f);
  }
  /* >64 sockets in one set: dup the readable end 70 times so the
   * device fd_set (64) cannot hold the set and the chunk-polling
   * path runs.  All dup fds name the same socket. */
  int dups[70];
  int ndups = 0;
  for (int i = 0; i < 70; ++i) {
    dups[i] = dup(sv[1]);
    if (dups[i] < 0)
      break;
    ++ndups;
  }
  ok = ok && ndups == 70 && write(sv[0], "y", 1) == 1;
  if (ndups == 70) {
    FD_ZERO(&rfds);
    int maxfd = 0;
    for (int i = 0; i < ndups; ++i) {
      FD_SET(dups[i], &rfds);
      if (dups[i] > maxfd)
        maxfd = dups[i];
    }
    struct timeval tv2 = {5, 0};
    int rc = select(maxfd + 1, &rfds, NULL, NULL, &tv2);
    stage("select-chunk", rc);
    ok = ok && rc >= 1 && FD_ISSET(dups[69], &rfds);
    ok = ok && read(sv[1], &c, 1) == 1 && c == 'y';
  }
  for (int i = 0; i < ndups; ++i)
    close(dups[i]);
  stage("select-poll", ok ? 0 : -1);
  close(sv[0]);
  close(sv[1]);
  return ok ? 0 : -1;
}

/* --- timeouts and options --- */

static int check_timeout_opts(void) {
  int sv[2];
  if (socketpair(AF_INET, SOCK_STREAM, 0, sv) != 0) {
    stage("timeout-socketpair", -1);
    return -1;
  }
  int ok = 1;
  struct timeval tv = {0, 200000}; /* 200 ms */
  ok = ok && setsockopt(sv[1], SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) == 0;
  struct timeval got = {9, 9};
  socklen_t got_len = sizeof(got);
  ok = ok && getsockopt(sv[1], SOL_SOCKET, SO_RCVTIMEO, &got, &got_len) == 0 &&
       got.tv_sec == 0 && got.tv_usec == 200000;
  char buf[16];
  struct timespec start, end;
  clock_gettime(CLOCK_MONOTONIC, &start);
  errno = 0;
  ssize_t rc = recv(sv[1], buf, sizeof(buf), 0);
  int saved = errno;
  clock_gettime(CLOCK_MONOTONIC, &end);
  long elapsed_ms = (long)(end.tv_sec - start.tv_sec) * 1000 +
                    (end.tv_nsec - start.tv_nsec) / 1000000;
  char line[128];
  snprintf(line, sizeof(line),
           "LIBC-L5-LLVM timeout-detail rc=%ld errno=%d elapsed_ms=%ld\n",
           (long)rc, saved, elapsed_ms);
  append_line(line);
  ok = ok && rc == -1 && saved == EAGAIN && elapsed_ms >= 100 &&
       elapsed_ms < 4000;
  /* SO_TYPE / SO_ERROR / SO_REUSEADDR / TCP_NODELAY / SO_LINGER */
  int type = 0;
  socklen_t type_len = sizeof(type);
  ok = ok && getsockopt(sv[0], SOL_SOCKET, SO_TYPE, &type, &type_len) == 0 &&
       type == SOCK_STREAM;
  int err = -1;
  socklen_t err_len = sizeof(err);
  ok = ok && getsockopt(sv[0], SOL_SOCKET, SO_ERROR, &err, &err_len) == 0 &&
       err == 0;
  int one = 1;
  ok = ok && setsockopt(sv[0], SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)) ==
                 0;
  ok = ok && setsockopt(sv[0], IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one)) ==
                 0;
  int nodelay = 0;
  socklen_t nodelay_len = sizeof(nodelay);
  ok = ok && getsockopt(sv[0], IPPROTO_TCP, TCP_NODELAY, &nodelay,
                        &nodelay_len) == 0 &&
       nodelay != 0;
  struct linger ling = {1, 5};
  ok = ok && setsockopt(sv[0], SOL_SOCKET, SO_LINGER, &ling, sizeof(ling)) ==
                 0;
  struct linger ling_got = {0, 0};
  socklen_t ling_len = sizeof(ling_got);
  ok = ok && getsockopt(sv[0], SOL_SOCKET, SO_LINGER, &ling_got, &ling_len) ==
                 0 &&
       ling_got.l_onoff != 0 && ling_got.l_linger == 5;
  stage("timeout-opts", ok ? 0 : -1);
  close(sv[0]);
  close(sv[1]);
  return ok ? 0 : -1;
}

/* --- netdb --- */

static int check_netdb(void) {
  int ok = 1;
  struct addrinfo hints;
  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  struct addrinfo *res = NULL;
  int rc = getaddrinfo("localhost", "http", &hints, &res);
  stage("getaddrinfo-localhost", rc);
  ok = ok && rc == 0 && res != NULL;
  if (res != NULL) {
    struct sockaddr_in *sin = (struct sockaddr_in *)res->ai_addr;
    ok = ok && res->ai_family == AF_INET &&
         sin->sin_addr.s_addr == htonl(INADDR_LOOPBACK) &&
         sin->sin_port == htons(80);
    freeaddrinfo(res);
    res = NULL;
  }
  rc = getaddrinfo("127.0.0.1", "12345", &hints, &res);
  ok = ok && rc == 0 && res != NULL;
  if (res != NULL) {
    struct sockaddr_in *sin = (struct sockaddr_in *)res->ai_addr;
    ok = ok && sin->sin_port == htons(12345);
    freeaddrinfo(res);
    res = NULL;
  }
  hints.ai_flags = AI_PASSIVE;
  rc = getaddrinfo(NULL, "0", &hints, &res);
  ok = ok && rc == 0 && res != NULL;
  if (res != NULL) {
    struct sockaddr_in *sin = (struct sockaddr_in *)res->ai_addr;
    ok = ok && sin->sin_addr.s_addr == INADDR_ANY;
    freeaddrinfo(res);
    res = NULL;
  }
  ok = ok && gai_strerror(EAI_NONAME) != NULL && gai_strerror(0) != NULL;
  /* getnameinfo numeric */
  struct sockaddr_in sin;
  memset(&sin, 0, sizeof(sin));
  sin.sin_family = AF_INET;
  sin.sin_port = htons(8080);
  sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  char host[NI_MAXHOST], serv[NI_MAXSERV];
  rc = getnameinfo((struct sockaddr *)&sin, sizeof(sin), host, sizeof(host),
                   serv, sizeof(serv), NI_NUMERICHOST | NI_NUMERICSERV);
  stage("getnameinfo", rc);
  ok = ok && rc == 0 && strcmp(host, "127.0.0.1") == 0 &&
       strcmp(serv, "8080") == 0;
  /* legacy hostent/servent */
  struct hostent *he = gethostbyname("localhost");
  ok = ok && he != NULL && he->h_addrtype == AF_INET && he->h_length == 4 &&
       he->h_addr_list[0] != NULL &&
       memcmp(he->h_addr_list[0], &sin.sin_addr, 4) == 0;
  struct in_addr loop = {htonl(INADDR_LOOPBACK)};
  he = gethostbyaddr(&loop, sizeof(loop), AF_INET);
  ok = ok && he != NULL && strcmp(he->h_name, "127.0.0.1") == 0;
  ok = ok && hstrerror(HOST_NOT_FOUND) != NULL;
  struct servent *se = getservbyname("https", "tcp");
  ok = ok && se != NULL && se->s_port == htons(443);
  se = getservbyport(htons(80), "tcp");
  ok = ok && se != NULL && strcmp(se->s_name, "http") == 0;
  char hostname[256];
  rc = gethostname(hostname, sizeof(hostname));
  char line[320];
  snprintf(line, sizeof(line), "LIBC-L5-LLVM hostname-detail rc=%d name=%s\n",
           rc, rc == 0 ? hostname : "");
  append_line(line);
  ok = ok && rc == 0 && hostname[0] != '\0';
  stage("netdb", ok ? 0 : -1);
  return ok ? 0 : -1;
}

/* --- inet text conversion --- */

static int check_inet(void) {
  int ok = 1;
  struct in_addr a4;
  char text[INET6_ADDRSTRLEN];
  ok = ok && inet_pton(AF_INET, "192.168.0.1", &a4) == 1 &&
       inet_ntop(AF_INET, &a4, text, sizeof(text)) != NULL &&
       strcmp(text, "192.168.0.1") == 0;
  ok = ok && inet_pton(AF_INET, "999.1.1.1", &a4) == 0 &&
       inet_pton(AF_INET, "1.2.3", &a4) == 0;
  struct in6_addr a6;
  ok = ok && inet_pton(AF_INET6, "::1", &a6) == 1 &&
       memcmp(&a6, &in6addr_loopback, sizeof(a6)) == 0 &&
       inet_ntop(AF_INET6, &a6, text, sizeof(text)) != NULL &&
       strcmp(text, "::1") == 0;
  ok = ok && inet_pton(AF_INET6, "2001:db8::ffff:1.2.3.4", &a6) == 1 &&
       inet_ntop(AF_INET6, &a6, text, sizeof(text)) != NULL &&
       strcmp(text, "2001:db8::ffff:102:304") == 0;
  ok = ok && inet_pton(AF_INET6, "1::2::3", &a6) == 0 &&
       inet_pton(AF_INET6, "12345::", &a6) == 0;
  ok = ok && memcmp(&in6addr_any, &(struct in6_addr){{0}}, sizeof(a6)) == 0;
  errno = 0;
  ok = ok && inet_pton(AF_UNIX, "x", &a4) == -1 && errno == EAFNOSUPPORT;
  ok = ok && inet_aton("127.1", &a4) == 1 &&
       a4.s_addr == htonl(INADDR_LOOPBACK) &&
       inet_addr("127.0.0.1") == htonl(INADDR_LOOPBACK) &&
       strcmp(inet_ntoa(a4), "127.0.0.1") == 0;
  ok = ok && htons(0x1234) == 0x3412 && ntohs(0x3412) == 0x1234 &&
       htonl(0x12345678u) == 0x78563412u &&
       ntohl(0x78563412u) == 0x12345678u;
  stage("inet", ok ? 0 : -1);
  return ok ? 0 : -1;
}

/* --- error paths --- */

static int check_errors(void) {
  int ok = 1;
  /* AF_UNIX is synthesised over loopback now; an unknown family
   * is the EAFNOSUPPORT case.  (Asserting AF_UNIX failure here
   * short-circuited the rest of this check through ok && ...,
   * leaving bound uninitialised for the connect below.) */
  int unix_sock = socket(AF_UNIX, SOCK_STREAM, 0);
  ok = ok && unix_sock >= 0;
  if (unix_sock >= 0)
    close(unix_sock);
  errno = 0;
  ok = ok && socket(99, SOCK_STREAM, 0) == -1 && errno == EAFNOSUPPORT;
  errno = 0;
  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  ok = ok && bind(999, (struct sockaddr *)&addr, sizeof(addr)) == -1 &&
       errno == EBADF;
  /* bind on a regular file fd is ENOTSOCK */
  FILE *f = fopen(result_path, "a");
  ok = ok && f != NULL;
  if (f != NULL) {
    errno = 0;
    ok = ok && bind(fileno(f), (struct sockaddr *)&addr, sizeof(addr)) == -1 &&
         errno == ENOTSOCK;
    fclose(f);
  }
  /* connect to a closed loopback port is ECONNREFUSED */
  int listener = socket(AF_INET, SOCK_STREAM, 0);
  ok = ok && listener >= 0;
  struct sockaddr_in bound;
  if (listener >= 0) {
    ok = ok && bind_loopback(listener, &bound) == 0;
    close(listener);
    int client = socket(AF_INET, SOCK_STREAM, 0);
    ok = ok && client >= 0 && set_timeouts(client, 5) == 0;
    if (client >= 0) {
      errno = 0;
      int rc = connect(client, (struct sockaddr *)&bound, sizeof(bound));
      int saved = errno;
      stage("connect-refused", rc);
      ok = ok && rc == -1 && saved == ECONNREFUSED;
      close(client);
    }
  }
  /* MSG_DONTWAIT on an empty socketpair is EAGAIN */
  int sv[2];
  ok = ok && socketpair(AF_INET, SOCK_STREAM, 0, sv) == 0;
  if (ok) {
    char buf[8];
    errno = 0;
    ok = ok && recv(sv[1], buf, sizeof(buf), MSG_DONTWAIT) == -1 &&
         errno == EAGAIN;
    errno = 0;
    ok = ok && shutdown(sv[0], 99) == -1 && errno == EINVAL;
    close(sv[0]);
    close(sv[1]);
  }
  stage("errors", ok ? 0 : -1);
  return ok ? 0 : -1;
}

int main(void) {
  atexit(atexit_trailer);
  FILE *f = fopen(result_path, "w");
  if (f != NULL)
    fclose(f);
  if (check_tcp() != 0)
    fail_mask |= CHK_TCP;
  if (check_udp() != 0)
    fail_mask |= CHK_UDP;
  if (check_fd() != 0)
    fail_mask |= CHK_FD;
  if (check_select_poll() != 0)
    fail_mask |= CHK_SELECT_POLL;
  if (check_timeout_opts() != 0)
    fail_mask |= CHK_TIMEOUT_OPTS;
  if (check_netdb() != 0)
    fail_mask |= CHK_NETDB;
  if (check_inet() != 0)
    fail_mask |= CHK_INET;
  if (check_errors() != 0)
    fail_mask |= CHK_ERRORS;
  char line[96];
  snprintf(line, sizeof(line), "LIBC-L5-LLVM checks done fail_mask=0x%x\n",
           fail_mask);
  append_line(line);
  return fail_mask == 0 ? 0 : 1;
}
