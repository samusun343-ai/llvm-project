//===-- socket_run.cpp - Phase 2c socket layer self-check -------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// BSD sockets over ws2.dll (libc-min src/socket.c), loopback only:
// no external network is touched, so this runs under QEMU with no
// network configuration (whether ws2 loopback works unconfigured is
// exactly what this measures).  See design/socket.md.
//
//   * TCP echo: bind 127.0.0.1:0, listen, std::thread accept,
//     connect, send/recv round trip, shutdown, EOF
//   * UDP: bind 127.0.0.1:0, sendto/recvfrom both ways
//   * getaddrinfo("localhost") + numeric, getnameinfo numeric
//   * fd integration: socketpair read/write, dup, select, poll,
//     fcntl(O_NONBLOCK) -> recv EAGAIN, close
//   * inet_pton/inet_ntop (v4+v6), htons/htonl
//   * setsockopt/getsockopt (SO_REUSEADDR, SO_RCVTIMEO, SO_TYPE,
//     SO_ERROR), getsockname/getpeername
//   * gethostname (informational only: QEMU hostname state is
//     unknown, so it does not gate pass)
//
// Every socket gets a receive timeout so a dead loopback fails
// instead of hanging.  Verdict in \Storage Card\RESULT-SOCKET.TXT,
// last line authoritative:
//   SOCKET DONE pass=<0|1> fail_mask=0x<hex>
// A missing file or missing DONE line is a failure (hang included).
//
// Diagnostics: each measured step also emits a "SOCKET stage ..."
// line with its return value and the errno/WSA code captured
// immediately after the call, and steps do not short-circuit past
// independent later steps.  The first QEMU run (artifact 11) failed
// at the first setsockopt (SO_RCVTIMEO: WSAENOPROTOOPT, CE ws2 has
// no such option; libc now enforces it locally) and the old
// short-circuit chains left bind/connect/select unmeasured, with
// only stale errno/WSA values in the summary lines.
//
//===----------------------------------------------------------------------===//

#include <arpa/inet.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <thread>
#include <unistd.h>

/* Diagnostic only: the raw WSA code behind a libc errno.  Imported
 * by ordinal from ws2.dll @17 via ws2.def (renamed local symbol). */
extern "C" __declspec(dllimport) int __wince_ws2_WSAGetLastError();

static const char result_path[] = "\\Storage Card\\RESULT-SOCKET.TXT";

enum {
  CHK_TCP_ECHO = 1u << 0,
  CHK_UDP = 1u << 1,
  CHK_GETADDRINFO = 1u << 2,
  CHK_FD = 1u << 3,
  CHK_INET = 1u << 4,
  CHK_OPTS = 1u << 5,
};

static FILE *out;
static unsigned fail_mask;

static void check(unsigned bit, const char *name, bool ok) {
  int e = errno;
  int w = __wince_ws2_WSAGetLastError();
  std::fprintf(out, "SOCKET %s %s errno=%d wsa=%d\n", name,
               ok ? "ok" : "FAIL", e, w);
  std::fflush(out);
  if (!ok)
    fail_mask |= bit;
}

/* Per-step diagnostic: call immediately after the measured call so
 * errno/WSA are that call's, not a later fprintf's. */
static void stage(const char *name, long rc) {
  int e = errno;
  int w = __wince_ws2_WSAGetLastError();
  std::fprintf(out, "SOCKET stage %s rc=%ld errno=%d wsa=%d\n", name, rc, e,
               w);
  std::fflush(out);
}

static bool set_timeout(int fd, int optname, const char *name) {
  struct timeval tv {5, 0};
  errno = 0;
  int rc = setsockopt(fd, SOL_SOCKET, optname, &tv, sizeof(tv));
  stage(name, rc);
  return rc == 0;
}

static bool set_timeouts(int fd, const char *rcv_name, const char *snd_name) {
  bool a = set_timeout(fd, SO_RCVTIMEO, rcv_name);
  bool b = set_timeout(fd, SO_SNDTIMEO, snd_name);
  return a && b;
}

static sockaddr_in loopback_addr(uint16_t port_host) {
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port_host);
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  return addr;
}

static bool recv_exact(int fd, char *buf, size_t len) {
  size_t done = 0;
  while (done < len) {
    ssize_t n = recv(fd, buf + done, len - done, 0);
    if (n <= 0)
      return false;
    done += (size_t)n;
  }
  return true;
}

int main() {
  out = std::fopen(result_path, "w");
  if (out == nullptr)
    return 1;

  /* --- inet_pton/ntop + byte order (no device traffic) --- */
  bool ok = htons(0x1234) == 0x3412 && ntohs(0x3412) == 0x1234 &&
            htonl(0x01020304u) == 0x04030201u;
  in_addr v4{};
  char text[INET6_ADDRSTRLEN];
  ok = ok && inet_pton(AF_INET, "127.0.0.1", &v4) == 1 &&
       v4.s_addr == htonl(INADDR_LOOPBACK) &&
       inet_ntop(AF_INET, &v4, text, sizeof(text)) != nullptr &&
       std::strcmp(text, "127.0.0.1") == 0 &&
       inet_pton(AF_INET, "999.1.1.1", &v4) == 0;
  in6_addr v6{};
  ok = ok && inet_pton(AF_INET6, "::1", &v6) == 1 &&
       inet_ntop(AF_INET6, &v6, text, sizeof(text)) != nullptr &&
       std::strcmp(text, "::1") == 0 &&
       inet_pton(AF_INET6, "2001:db8::1", &v6) == 1 &&
       inet_ntop(AF_INET6, &v6, text, sizeof(text)) != nullptr &&
       std::strcmp(text, "2001:db8::1") == 0;
  check(CHK_INET, "inet", ok);

  /* --- getaddrinfo localhost + numeric, getnameinfo numeric --- */
  addrinfo hints{};
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  addrinfo *res = nullptr;
  errno = 0;
  int gai = getaddrinfo("localhost", "0", &hints, &res);
  std::fprintf(out, "SOCKET gai-detail localhost rc=%d errno=%d wsa=%d\n",
               gai, errno, __wince_ws2_WSAGetLastError());
  ok = gai == 0 && res != nullptr && res->ai_family == AF_INET &&
       ((sockaddr_in *)res->ai_addr)->sin_addr.s_addr ==
           htonl(INADDR_LOOPBACK);
  if (res != nullptr)
    freeaddrinfo(res);
  res = nullptr;
  gai = getaddrinfo("127.0.0.1", "80", &hints, &res);
  ok = ok && gai == 0 && res != nullptr &&
       ntohs(((sockaddr_in *)res->ai_addr)->sin_port) == 80;
  char host[NI_MAXHOST], serv[NI_MAXSERV];
  ok = ok && res != nullptr &&
       getnameinfo(res->ai_addr, res->ai_addrlen, host, sizeof(host), serv,
                   sizeof(serv), NI_NUMERICHOST | NI_NUMERICSERV) == 0 &&
       std::strcmp(host, "127.0.0.1") == 0 && std::strcmp(serv, "80") == 0;
  if (res != nullptr)
    freeaddrinfo(res);
  char hostname[128];
  errno = 0;
  int hn = gethostname(hostname, sizeof(hostname));
  std::fprintf(out, "SOCKET hostname-detail rc=%d name=%s errno=%d wsa=%d\n",
               hn, hn == 0 ? hostname : "(none)", errno,
               __wince_ws2_WSAGetLastError());
  check(CHK_GETADDRINFO, "getaddrinfo", ok);

  /* --- TCP loopback echo with an accept thread --- */
  errno = 0;
  int listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  stage("tcp.socket-listener", listener);
  sockaddr_in addr = loopback_addr(0);
  ok = listener >= 0;
  if (ok)
    ok = set_timeouts(listener, "tcp.setsockopt-rcvtimeo-listener",
                      "tcp.setsockopt-sndtimeo-listener") &&
         ok;
  if (listener >= 0) {
    errno = 0;
    int rc = bind(listener, (sockaddr *)&addr, sizeof(addr));
    stage("tcp.bind", rc);
    ok = ok && rc == 0;
    errno = 0;
    rc = listen(listener, 4);
    stage("tcp.listen", rc);
    ok = ok && rc == 0;
    socklen_t addrlen = sizeof(addr);
    errno = 0;
    rc = getsockname(listener, (sockaddr *)&addr, &addrlen);
    stage("tcp.getsockname", rc);
    ok = ok && rc == 0 && addr.sin_family == AF_INET && addr.sin_port != 0;
  }
  std::fprintf(out, "SOCKET tcp-detail listener=%d port=%u errno=%d wsa=%d\n",
               listener, (unsigned)ntohs(addr.sin_port), errno,
               __wince_ws2_WSAGetLastError());
  std::fflush(out);

  bool server_ok = false;
  std::thread server;
  if (ok) {
    server = std::thread([&] {
      sockaddr_in peer{};
      socklen_t peerlen = sizeof(peer);
      int conn = accept(listener, (sockaddr *)&peer, &peerlen);
      if (conn < 0)
        return;
      /* No stage() here: stdio has no thread lock, and the main
       * thread is printing its own stages concurrently. */
      struct timeval tv {5, 0};
      setsockopt(conn, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
      setsockopt(conn, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
      char buf[64];
      ssize_t n = recv(conn, buf, sizeof(buf), 0);
      bool echo_ok = n > 0 && send(conn, buf, (size_t)n, 0) == n;
      /* Second round trip through read/write (fd integration). */
      n = read(conn, buf, sizeof(buf));
      echo_ok = echo_ok && n > 0 && write(conn, buf, (size_t)n) == n;
      server_ok = echo_ok && peer.sin_family == AF_INET;
      close(conn);
    });
  }

  errno = 0;
  int client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  stage("tcp.socket-client", client);
  bool client_ok = client >= 0;
  if (client_ok)
    client_ok = set_timeouts(client, "tcp.setsockopt-rcvtimeo-client",
                             "tcp.setsockopt-sndtimeo-client") &&
                client_ok;
  if (client >= 0) {
    errno = 0;
    int rc = connect(client, (sockaddr *)&addr, sizeof(addr));
    stage("tcp.connect", rc);
    client_ok = client_ok && rc == 0;
  }
  ok = ok && client_ok;
  const char msg1[] = "hello socket";
  char buf[64];
  if (client >= 0) {
    errno = 0;
    ssize_t n = send(client, msg1, sizeof(msg1), 0);
    stage("tcp.send", (long)n);
    ok = ok && n == (ssize_t)sizeof(msg1) &&
         recv_exact(client, buf, sizeof(msg1)) &&
         std::memcmp(buf, msg1, sizeof(msg1)) == 0;
    const char msg2[] = "second round";
    errno = 0;
    n = write(client, msg2, sizeof(msg2));
    stage("tcp.write", (long)n);
    ok = ok && n == (ssize_t)sizeof(msg2) &&
         recv_exact(client, buf, sizeof(msg2)) &&
         std::memcmp(buf, msg2, sizeof(msg2)) == 0;
  }

  /* Options + peer name on the connected socket. */
  bool opts_ok = client >= 0;
  int one = 1, type = 0, err = -1;
  socklen_t optlen = sizeof(type);
  if (client >= 0) {
    errno = 0;
    int rc = setsockopt(client, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    stage("opts.setsockopt-reuseaddr", rc);
    opts_ok = opts_ok && rc == 0;
    errno = 0;
    rc = getsockopt(client, SOL_SOCKET, SO_TYPE, &type, &optlen);
    stage("opts.getsockopt-type", rc);
    opts_ok = opts_ok && rc == 0 && type == SOCK_STREAM;
    optlen = sizeof(err);
    errno = 0;
    rc = getsockopt(client, SOL_SOCKET, SO_ERROR, &err, &optlen);
    stage("opts.getsockopt-error", rc);
    opts_ok = opts_ok && rc == 0 && err == 0;
    timeval tv{};
    optlen = sizeof(tv);
    errno = 0;
    rc = getsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &tv, &optlen);
    stage("opts.getsockopt-rcvtimeo", rc);
    opts_ok = opts_ok && rc == 0 && tv.tv_sec == 5;
    std::fprintf(out, "SOCKET opts-detail type=%d err=%d rcvtimeo-sec=%ld\n",
                 type, err, (long)tv.tv_sec);
    std::fflush(out);
    sockaddr_in peer{};
    socklen_t peerlen = sizeof(peer);
    errno = 0;
    rc = getpeername(client, (sockaddr *)&peer, &peerlen);
    stage("opts.getpeername", rc);
    opts_ok = opts_ok && rc == 0 && peer.sin_port == addr.sin_port;
  }
  check(CHK_OPTS, "opts", opts_ok);

  if (client >= 0) {
    errno = 0;
    int rc = shutdown(client, SHUT_WR);
    stage("tcp.shutdown", rc);
    ok = ok && rc == 0;
  }
  if (server.joinable())
    server.join();
  ok = ok && server_ok;
  /* Server closed after echoing: recv now reports EOF. */
  if (client >= 0) {
    errno = 0;
    ssize_t n = recv(client, buf, sizeof(buf), 0);
    stage("tcp.recv-eof", (long)n);
    ok = ok && n == 0;
    errno = 0;
    int rc = close(client);
    stage("tcp.close-client", rc);
  }
  if (listener >= 0) {
    errno = 0;
    int rc = close(listener);
    stage("tcp.close-listener", rc);
  }
  check(CHK_TCP_ECHO, "tcp-echo", ok);

  /* --- UDP loopback both ways --- */
  errno = 0;
  int udp_a = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  stage("udp.socket-a", udp_a);
  errno = 0;
  int udp_b = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  stage("udp.socket-b", udp_b);
  sockaddr_in addr_a = loopback_addr(0);
  ok = udp_a >= 0 && udp_b >= 0;
  if (udp_a >= 0)
    ok = set_timeouts(udp_a, "udp.setsockopt-rcvtimeo-a",
                      "udp.setsockopt-sndtimeo-a") &&
         ok;
  if (udp_b >= 0)
    ok = set_timeouts(udp_b, "udp.setsockopt-rcvtimeo-b",
                      "udp.setsockopt-sndtimeo-b") &&
         ok;
  if (udp_a >= 0) {
    errno = 0;
    int rc = bind(udp_a, (sockaddr *)&addr_a, sizeof(addr_a));
    stage("udp.bind", rc);
    ok = ok && rc == 0;
    socklen_t addrlen = sizeof(addr_a);
    errno = 0;
    rc = getsockname(udp_a, (sockaddr *)&addr_a, &addrlen);
    stage("udp.getsockname", rc);
    ok = ok && rc == 0 && addr_a.sin_port != 0;
  }
  const char ping[] = "udp-ping";
  if (udp_b >= 0) {
    errno = 0;
    ssize_t n = sendto(udp_b, ping, sizeof(ping), 0, (sockaddr *)&addr_a,
                       sizeof(addr_a));
    stage("udp.sendto", (long)n);
    ok = ok && n == (ssize_t)sizeof(ping);
  }
  sockaddr_in from{};
  socklen_t fromlen = sizeof(from);
  ssize_t n = -1;
  if (udp_a >= 0) {
    errno = 0;
    n = recvfrom(udp_a, buf, sizeof(buf), 0, (sockaddr *)&from, &fromlen);
    stage("udp.recvfrom", (long)n);
  }
  ok = ok && n == (ssize_t)sizeof(ping) &&
       std::memcmp(buf, ping, sizeof(ping)) == 0 &&
       from.sin_family == AF_INET &&
       from.sin_addr.s_addr == htonl(INADDR_LOOPBACK);
  const char pong[] = "udp-pong";
  if (udp_a >= 0 && udp_b >= 0) {
    errno = 0;
    n = sendto(udp_a, pong, sizeof(pong), 0, (sockaddr *)&from, fromlen);
    stage("udp.sendto-back", (long)n);
    ok = ok && n == (ssize_t)sizeof(pong);
    errno = 0;
    n = recvfrom(udp_b, buf, sizeof(buf), 0, nullptr, nullptr);
    stage("udp.recvfrom-back", (long)n);
    ok = ok && n == (ssize_t)sizeof(pong) &&
         std::memcmp(buf, pong, sizeof(pong)) == 0;
  }
  if (udp_a >= 0) {
    errno = 0;
    stage("udp.close-a", close(udp_a));
  }
  if (udp_b >= 0) {
    errno = 0;
    stage("udp.close-b", close(udp_b));
  }
  check(CHK_UDP, "udp", ok);

  /* --- fd integration over a socketpair --- */
  int sv[2] = {-1, -1};
  errno = 0;
  int sp_rc = socketpair(AF_INET, SOCK_STREAM, 0, sv);
  stage("fd.socketpair", sp_rc);
  ok = sp_rc == 0;
  if (ok)
    ok = set_timeouts(sv[0], "fd.setsockopt-rcvtimeo-0",
                      "fd.setsockopt-sndtimeo-0") &&
         ok;
  if (ok)
    ok = set_timeouts(sv[1], "fd.setsockopt-rcvtimeo-1",
                      "fd.setsockopt-sndtimeo-1") &&
         ok;
  if (sv[0] >= 0) {
    errno = 0;
    ssize_t wn = write(sv[0], msg1, sizeof(msg1));
    stage("fd.write", (long)wn);
    ok = ok && wn == (ssize_t)sizeof(msg1);
  }
  if (sv[1] >= 0) {
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(sv[1], &rfds);
    timeval sel_tv{5, 0};
    errno = 0;
    int rc = select(sv[1] + 1, &rfds, nullptr, nullptr, &sel_tv);
    stage("fd.select", rc);
    ok = ok && rc == 1 && FD_ISSET(sv[1], &rfds);
    errno = 0;
    ssize_t rn = read(sv[1], buf, sizeof(msg1));
    stage("fd.read", (long)rn);
    ok = ok && rn == (ssize_t)sizeof(msg1) &&
         std::memcmp(buf, msg1, sizeof(msg1)) == 0;
  }
  /* poll + dup: write via the dup, read the original, close the
   * dup and confirm the original still works. */
  const char msg2[] = "second round";
  int dup_fd = sv[0] >= 0 ? dup(sv[0]) : -1;
  stage("fd.dup", dup_fd);
  if (dup_fd >= 0) {
    errno = 0;
    ssize_t wn = write(dup_fd, msg2, sizeof(msg2));
    stage("fd.write-dup", (long)wn);
    ok = ok && wn == (ssize_t)sizeof(msg2);
  } else {
    ok = false;
  }
  if (sv[1] >= 0) {
    pollfd pfd{sv[1], POLLIN, 0};
    errno = 0;
    int rc = poll(&pfd, 1, 5000);
    stage("fd.poll", rc);
    ok = ok && rc == 1 && (pfd.revents & POLLIN) != 0;
    errno = 0;
    ssize_t rn = read(sv[1], buf, sizeof(msg2));
    stage("fd.read-2", (long)rn);
    ok = ok && rn == (ssize_t)sizeof(msg2) &&
         std::memcmp(buf, msg2, sizeof(msg2)) == 0;
  }
  if (dup_fd >= 0) {
    errno = 0;
    int rc = close(dup_fd);
    stage("fd.close-dup", rc);
    ok = ok && rc == 0;
  }
  if (sv[0] >= 0 && sv[1] >= 0) {
    errno = 0;
    ssize_t wn = write(sv[0], msg1, sizeof(msg1));
    stage("fd.write-after-dup-close", (long)wn);
    ok = ok && wn == (ssize_t)sizeof(msg1);
    errno = 0;
    ssize_t rn = read(sv[1], buf, sizeof(msg1));
    stage("fd.read-after-dup-close", (long)rn);
    ok = ok && rn == (ssize_t)sizeof(msg1) &&
         std::memcmp(buf, msg1, sizeof(msg1)) == 0;
  }
  /* O_NONBLOCK: empty recv is EAGAIN, then restore blocking. */
  if (sv[1] >= 0) {
    errno = 0;
    int rc = fcntl(sv[1], F_SETFL, O_NONBLOCK);
    stage("fd.fcntl-nonblock", rc);
    ok = ok && rc == 0 && (fcntl(sv[1], F_GETFL) & O_NONBLOCK) != 0;
    errno = 0;
    ssize_t rn = recv(sv[1], buf, sizeof(buf), 0);
    int recv_errno = errno;
    stage("fd.recv-nonblock", (long)rn);
    ok = ok && rn == -1 && recv_errno == EAGAIN;
    errno = 0;
    rc = fcntl(sv[1], F_SETFL, 0);
    stage("fd.fcntl-blocking", rc);
    ok = ok && rc == 0;
  }
  /* Bad fd / non-socket errors are honest. */
  errno = 0;
  ssize_t bad_n = send(-1, msg1, sizeof(msg1), 0);
  int bad_errno = errno;
  stage("fd.send-badfd", (long)bad_n);
  ok = ok && bad_n == -1 && bad_errno == EBADF;
  if (sv[0] >= 0) {
    errno = 0;
    stage("fd.close-0", close(sv[0]));
  }
  if (sv[1] >= 0) {
    errno = 0;
    stage("fd.close-1", close(sv[1]));
  }
  check(CHK_FD, "fd", ok);

  std::fprintf(out, "SOCKET DONE pass=%d fail_mask=0x%x\n",
               fail_mask == 0 ? 1 : 0, fail_mask);
  std::fclose(out);
  return fail_mask == 0 ? 0 : 1;
}
