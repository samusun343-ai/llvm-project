/* Host-only functional test for the Phase 2c socket layer (NOT
 * built for WinCE).  file.c + socket.c + errno.c + crt/utfconv.c
 * are compiled for the host with their public symbols renamed to
 * wince_*; host_socket_shim.c provides the ws2 entry points over
 * host sockets (Winsock values/layouts emulated) and
 * host_posix_shim.c the coredll file primitives.  This exercises
 * fd integration, TCP/UDP loopback, select/poll, nonblocking,
 * options translation and name resolution for real; it does not
 * prove device behaviour (ws2 loopback unconfigured, sockaddr
 * filling) -- that is socket_run.cpp's job under QEMU.
 *
 * Build and run from wince-sysroot/:
 *   RENAMES="-D__errno_location=wince___errno_location
 *     -Daccept=wince_accept -Daccept4=wince_accept4 -Daccess=wince_access
 *     -Dbind=wince_bind -Dchdir=wince_chdir -Dclose=wince_close
 *     -Dconnect=wince_connect -Dcreat=wince_creat -Ddup=wince_dup
 *     -Ddup2=wince_dup2 -Dfcntl=wince_fcntl
 *     -Dfreeaddrinfo=wince_freeaddrinfo -Dgai_strerror=wince_gai_strerror
 *     -Dgetaddrinfo=wince_getaddrinfo -Dgetcwd=wince_getcwd
 *     -Dgethostbyaddr=wince_gethostbyaddr
 *     -Dgethostbyname=wince_gethostbyname -Dgethostname=wince_gethostname
 *     -Dgetnameinfo=wince_getnameinfo -Dgetpeername=wince_getpeername
 *     -Dgetsockname=wince_getsockname -Dgetsockopt=wince_getsockopt
 *     -Dgetservbyname=wince_getservbyname
 *     -Dgetservbyport=wince_getservbyport -Dh_errno=wince_h_errno
 *     -Dhtonl=wince_htonl -Dhtons=wince_htons
 *     -Dhstrerror=wince_hstrerror -Din6addr_any=wince_in6addr_any
 *     -Din6addr_loopback=wince_in6addr_loopback
 *     -Dinet_addr=wince_inet_addr -Dinet_aton=wince_inet_aton
 *     -Dinet_ntoa=wince_inet_ntoa -Dinet_ntop=wince_inet_ntop
 *     -Dinet_pton=wince_inet_pton -Disatty=wince_isatty
 *     -Dlisten=wince_listen -Dlseek=wince_lseek -Dntohl=wince_ntohl
 *     -Dntohs=wince_ntohs -Dopen=wince_open -Dopenat=wince_openat
 *     -Dpipe=wince_pipe -Dpoll=wince_poll -Dppoll=wince_ppoll
 *     -Dpselect=wince_pselect -Dread=wince_read -Dreadv=wince_readv
 *     -Drecv=wince_recv -Drecvfrom=wince_recvfrom
 *     -Drecvmsg=wince_recvmsg -Dselect=wince_select -Dsend=wince_send
 *     -Dsendmsg=wince_sendmsg -Dsendto=wince_sendto
 *     -Dsetsockopt=wince_setsockopt -Dshutdown=wince_shutdown
 *     -Dsocket=wince_socket -Dsocketpair=wince_socketpair
 *     -Dunlink=wince_unlink -Dwrite=wince_write -Dwritev=wince_writev"
 *   for f in file socket errno; do
 *     clang -std=c11 -Wall -Wextra $RENAMES -I libc-min/include \
 *       -I include -c libc-min/src/$f.c -o /tmp/host_$f.o; done
 *   clang -std=c11 -Wall -Wextra -c crt/utfconv.c -o /tmp/host_utfconv.o
 *   clang -std=c11 -Wall -Wextra \
 *     -c libc-min/tests/host_posix_shim.c -o /tmp/host_posix_shim.o
 *   clang -std=c11 -Wall -Wextra \
 *     -c libc-min/tests/host_socket_shim.c -o /tmp/host_socket_shim.o
 *   clang -std=c11 -Wall -Wextra $RENAMES -I libc-min/include \
 *     -I include -c libc-min/tests/host_socket_test.c \
 *     -o /tmp/host_socket_test.o
 *   clang /tmp/host_file.o /tmp/host_socket.o /tmp/host_errno.o \
 *     /tmp/host_utfconv.o /tmp/host_posix_shim.o \
 *     /tmp/host_socket_shim.o /tmp/host_socket_test.o \
 *     -pthread -o /tmp/host_socket_test
 *   /tmp/host_socket_test
 */

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

void __wince_fd_init(const char *module_path_utf8);
void host_posix_setup(void);
/* Host pthread, declared by hand: <pthread.h> here is libc-min's. */
int pthread_create(unsigned long *thread, const void *attr,
                   void *(*start)(void *), void *arg);
int pthread_join(unsigned long thread, void **retval);

static int fails;
#define CHECK(c)                                                       \
  do {                                                                 \
    if (!(c)) {                                                        \
      printf("FAIL %s:%d %s errno=%d\n", __FILE__, __LINE__, #c,       \
             errno);                                                   \
      fails++;                                                         \
    }                                                                  \
  } while (0)

static int set_timeouts(int fd) {
  struct timeval tv = {5, 0};
  return setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) == 0 &&
         setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) == 0;
}

static struct sockaddr_in loopback_addr(uint16_t port_host) {
  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port_host);
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  return addr;
}

static int listener_fd;
static int server_ok;
static void *server_thread(void *arg) {
  (void)arg;
  struct sockaddr_in peer;
  socklen_t peerlen = sizeof(peer);
  int conn = accept(listener_fd, (struct sockaddr *)&peer, &peerlen);
  if (conn < 0)
    return NULL;
  set_timeouts(conn);
  char buf[64];
  ssize_t n = recv(conn, buf, sizeof(buf), 0);
  int ok = n > 0 && send(conn, buf, (size_t)n, 0) == n;
  n = read(conn, buf, sizeof(buf));
  ok = ok && n > 0 && write(conn, buf, (size_t)n) == n;
  server_ok = ok && peer.sin_family == AF_INET;
  close(conn);
  return NULL;
}

int main(void) {
  host_posix_setup();
  __wince_fd_init("\\Storage Card\\host_socket_test.exe");

  /* inet_pton/ntop, byte order, inet_aton grammar. */
  CHECK(htons(0x1234) == 0x3412 && htonl(0x01020304u) == 0x04030201u);
  struct in_addr v4;
  char text[INET6_ADDRSTRLEN];
  CHECK(inet_pton(AF_INET, "127.0.0.1", &v4) == 1 &&
        v4.s_addr == htonl(INADDR_LOOPBACK));
  CHECK(inet_ntop(AF_INET, &v4, text, sizeof(text)) != NULL &&
        strcmp(text, "127.0.0.1") == 0);
  CHECK(inet_pton(AF_INET, "999.1.1.1", &v4) == 0);
  CHECK(inet_pton(AF_INET, "127.1", &v4) == 0); /* pton is strict */
  CHECK(inet_aton("127.1", &v4) == 1 &&
        v4.s_addr == htonl(INADDR_LOOPBACK));
  CHECK(strcmp(inet_ntoa(v4), "127.0.0.1") == 0);
  struct in6_addr v6;
  CHECK(inet_pton(AF_INET6, "::1", &v6) == 1 &&
        inet_ntop(AF_INET6, &v6, text, sizeof(text)) != NULL &&
        strcmp(text, "::1") == 0);
  CHECK(inet_pton(AF_INET6, "2001:db8:0:0:0:0:2:1", &v6) == 1 &&
        inet_ntop(AF_INET6, &v6, text, sizeof(text)) != NULL &&
        strcmp(text, "2001:db8::2:1") == 0);
  CHECK(inet_pton(AF_INET6, "::ffff:127.0.0.1", &v6) == 1 &&
        inet_ntop(AF_INET6, &v6, text, sizeof(text)) != NULL &&
        strcmp(text, "::ffff:127.0.0.1") == 0);
  CHECK(inet_pton(AF_INET6, "1::2::3", &v6) == 0);
  CHECK(inet_pton(AF_UNIX, "x", &v4) == -1 && errno == EAFNOSUPPORT);

  /* getaddrinfo: localhost/numeric local, real name via shim. */
  struct addrinfo hints;
  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  struct addrinfo *res = NULL;
  CHECK(getaddrinfo("localhost", "80", &hints, &res) == 0 && res != NULL &&
        ((struct sockaddr_in *)res->ai_addr)->sin_addr.s_addr ==
            htonl(INADDR_LOOPBACK) &&
        ntohs(((struct sockaddr_in *)res->ai_addr)->sin_port) == 80);
  char host[NI_MAXHOST], serv[NI_MAXSERV];
  CHECK(res != NULL &&
        getnameinfo(res->ai_addr, res->ai_addrlen, host, sizeof(host),
                    serv, sizeof(serv),
                    NI_NUMERICHOST | NI_NUMERICSERV) == 0 &&
        strcmp(host, "127.0.0.1") == 0 && strcmp(serv, "80") == 0);
  freeaddrinfo(res);
  res = NULL;
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = 0;
  CHECK(getaddrinfo(NULL, "0", &hints, &res) == 0 && res != NULL &&
        res->ai_next != NULL); /* stream + dgram */
  freeaddrinfo(res);
  res = NULL;
  hints.ai_flags = AI_NUMERICHOST;
  CHECK(getaddrinfo("256.256.256.256", NULL, &hints, &res) == EAI_NONAME);
  hints.ai_flags = 0;
  CHECK(gai_strerror(EAI_NONAME) != NULL);
  struct hostent *he = gethostbyname("localhost");
  CHECK(he != NULL && he->h_addrtype == AF_INET && he->h_length == 4 &&
        memcmp(he->h_addr, &v4, 4) == 0);
  CHECK(getservbyname("http", "tcp") != NULL &&
        ntohs((uint16_t)getservbyname("http", "tcp")->s_port) == 80);
  char hostname[128];
  CHECK(gethostname(hostname, sizeof(hostname)) == 0 && hostname[0] != '\0');

  /* TCP echo with accept thread. */
  listener_fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  struct sockaddr_in addr = loopback_addr(0);
  CHECK(listener_fd >= 0 && set_timeouts(listener_fd) &&
        bind(listener_fd, (struct sockaddr *)&addr, sizeof(addr)) == 0 &&
        listen(listener_fd, 4) == 0);
  socklen_t addrlen = sizeof(addr);
  CHECK(getsockname(listener_fd, (struct sockaddr *)&addr, &addrlen) == 0 &&
        addr.sin_port != 0);
  unsigned long thread;
  CHECK(pthread_create(&thread, NULL, server_thread, NULL) == 0);
  int client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  CHECK(client >= 0 && set_timeouts(client) &&
        connect(client, (struct sockaddr *)&addr, sizeof(addr)) == 0);
  const char msg1[] = "hello socket";
  char buf[64];
  CHECK(send(client, msg1, sizeof(msg1), 0) == (ssize_t)sizeof(msg1) &&
        recv(client, buf, sizeof(msg1), MSG_WAITALL) ==
            (ssize_t)sizeof(msg1) &&
        memcmp(buf, msg1, sizeof(msg1)) == 0);
  const char msg2[] = "second round";
  CHECK(write(client, msg2, sizeof(msg2)) == (ssize_t)sizeof(msg2) &&
        read(client, buf, sizeof(msg2)) == (ssize_t)sizeof(msg2) &&
        memcmp(buf, msg2, sizeof(msg2)) == 0);
  /* Options translation. */
  int one = 1, type = 0, err = -1;
  socklen_t optlen = sizeof(type);
  CHECK(setsockopt(client, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)) ==
            0 &&
        getsockopt(client, SOL_SOCKET, SO_TYPE, &type, &optlen) == 0 &&
        type == SOCK_STREAM);
  optlen = sizeof(err);
  CHECK(getsockopt(client, SOL_SOCKET, SO_ERROR, &err, &optlen) == 0 &&
        err == 0);
  struct timeval tv;
  optlen = sizeof(tv);
  CHECK(getsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &tv, &optlen) == 0 &&
        tv.tv_sec == 5 && tv.tv_usec == 0);
  struct linger ling = {1, 5};
  CHECK(setsockopt(client, SOL_SOCKET, SO_LINGER, &ling, sizeof(ling)) ==
        0);
  struct linger ling2 = {0, 0};
  optlen = sizeof(ling2);
  CHECK(getsockopt(client, SOL_SOCKET, SO_LINGER, &ling2, &optlen) == 0 &&
        ling2.l_onoff == 1 && ling2.l_linger == 5);
  struct sockaddr_in peer;
  socklen_t peerlen = sizeof(peer);
  CHECK(getpeername(client, (struct sockaddr *)&peer, &peerlen) == 0 &&
        peer.sin_port == addr.sin_port);
  CHECK(shutdown(client, SHUT_WR) == 0);
  pthread_join(thread, NULL);
  CHECK(server_ok);
  CHECK(recv(client, buf, sizeof(buf), 0) == 0); /* EOF */
  close(client);
  close(listener_fd);

  /* Connect refused is ECONNREFUSED, not a WSA code. */
  int refused = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  struct sockaddr_in dead = loopback_addr(1);
  errno = 0;
  CHECK(refused >= 0 && set_timeouts(refused) &&
        connect(refused, (struct sockaddr *)&dead, sizeof(dead)) == -1 &&
        errno == ECONNREFUSED);
  close(refused);

  /* UDP both ways. */
  int udp_a = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  int udp_b = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  struct sockaddr_in addr_a = loopback_addr(0);
  CHECK(udp_a >= 0 && udp_b >= 0 && set_timeouts(udp_a) &&
        set_timeouts(udp_b) &&
        bind(udp_a, (struct sockaddr *)&addr_a, sizeof(addr_a)) == 0);
  addrlen = sizeof(addr_a);
  CHECK(getsockname(udp_a, (struct sockaddr *)&addr_a, &addrlen) == 0 &&
        addr_a.sin_port != 0);
  const char ping[] = "udp-ping";
  errno = 0;
  ssize_t sent = sendto(udp_b, ping, sizeof(ping), 0,
                        (struct sockaddr *)&addr_a, sizeof(addr_a));
  if (sent < 0 && (errno == EPERM || errno == EACCES)) {
    /* Some host sandboxes forbid UDP outright (this VM returns
     * EPERM for loopback sendto); bind/getsockname above still
     * ran.  The device sample keeps UDP strict. */
    printf("host_socket_test: UDP skipped, host forbids it (errno=%d)\n",
           errno);
  } else {
    CHECK(sent == (ssize_t)sizeof(ping));
    struct sockaddr_in from;
    socklen_t fromlen = sizeof(from);
    CHECK(recvfrom(udp_a, buf, sizeof(buf), 0, (struct sockaddr *)&from,
                   &fromlen) == (ssize_t)sizeof(ping) &&
          memcmp(buf, ping, sizeof(ping)) == 0 &&
          from.sin_addr.s_addr == htonl(INADDR_LOOPBACK));
    const char pong[] = "udp-pong";
    CHECK(sendto(udp_a, pong, sizeof(pong), 0, (struct sockaddr *)&from,
                 fromlen) == (ssize_t)sizeof(pong) &&
          recvfrom(udp_b, buf, sizeof(buf), 0, NULL, NULL) ==
              (ssize_t)sizeof(pong));
  }
  close(udp_a);
  close(udp_b);

  /* fd integration: socketpair, select, poll, dup, nonblocking. */
  int sv[2] = {-1, -1};
  CHECK(socketpair(AF_INET, SOCK_STREAM, 0, sv) == 0 &&
        set_timeouts(sv[0]) && set_timeouts(sv[1]));
  CHECK(write(sv[0], msg1, sizeof(msg1)) == (ssize_t)sizeof(msg1));
  fd_set rfds;
  FD_ZERO(&rfds);
  FD_SET(sv[1], &rfds);
  struct timeval sel_tv = {5, 0};
  CHECK(select(sv[1] + 1, &rfds, NULL, NULL, &sel_tv) == 1 &&
        FD_ISSET(sv[1], &rfds));
  CHECK(read(sv[1], buf, sizeof(msg1)) == (ssize_t)sizeof(msg1) &&
        memcmp(buf, msg1, sizeof(msg1)) == 0);
  int dup_fd = dup(sv[0]);
  CHECK(dup_fd >= 0 &&
        write(dup_fd, msg2, sizeof(msg2)) == (ssize_t)sizeof(msg2));
  struct pollfd pfd = {sv[1], POLLIN, 0};
  CHECK(poll(&pfd, 1, 5000) == 1 && (pfd.revents & POLLIN) != 0 &&
        read(sv[1], buf, sizeof(msg2)) == (ssize_t)sizeof(msg2));
  CHECK(close(dup_fd) == 0 &&
        write(sv[0], msg1, sizeof(msg1)) == (ssize_t)sizeof(msg1) &&
        read(sv[1], buf, sizeof(msg1)) == (ssize_t)sizeof(msg1));
  /* dup2 onto a chosen slot, sharing the socket. */
  int dup2_fd = dup2(sv[0], 40);
  CHECK(dup2_fd == 40 &&
        write(dup2_fd, msg2, sizeof(msg2)) == (ssize_t)sizeof(msg2) &&
        read(sv[1], buf, sizeof(msg2)) == (ssize_t)sizeof(msg2));
  close(dup2_fd);
  CHECK(fcntl(sv[1], F_SETFL, O_NONBLOCK) == 0 &&
        (fcntl(sv[1], F_GETFL) & O_NONBLOCK) != 0);
  errno = 0;
  CHECK(recv(sv[1], buf, sizeof(buf), 0) == -1 && errno == EAGAIN);
  errno = 0;
  CHECK(recv(sv[1], buf, sizeof(buf), MSG_DONTWAIT) == -1 &&
        errno == EAGAIN);
  CHECK(fcntl(sv[1], F_SETFL, 0) == 0 &&
        (fcntl(sv[1], F_GETFL) & O_NONBLOCK) == 0);
  /* SO_RCVTIMEO is enforced locally (CE ws2 rejects the option
   * with WSAENOPROTOOPT): a short timeout on an idle socket
   * expires as EAGAIN, and getsockopt reports the stored value. */
  struct timeval short_tv = {0, 200000};
  CHECK(setsockopt(sv[1], SOL_SOCKET, SO_RCVTIMEO, &short_tv,
                   sizeof(short_tv)) == 0);
  struct timeval got_tv = {0, 0};
  socklen_t got_len = sizeof(got_tv);
  CHECK(getsockopt(sv[1], SOL_SOCKET, SO_RCVTIMEO, &got_tv, &got_len) ==
            0 &&
        got_tv.tv_sec == 0 && got_tv.tv_usec == 200000);
  errno = 0;
  CHECK(recv(sv[1], buf, sizeof(buf), 0) == -1 && errno == EAGAIN);
  CHECK(set_timeouts(sv[1]));
  /* select timeout on an idle socket is 0, poll likewise. */
  FD_ZERO(&rfds);
  FD_SET(sv[1], &rfds);
  struct timeval zero = {0, 0};
  CHECK(select(sv[1] + 1, &rfds, NULL, NULL, &zero) == 0 &&
        !FD_ISSET(sv[1], &rfds));
  struct pollfd idle = {sv[1], POLLIN, 0};
  CHECK(poll(&idle, 1, 0) == 0 && idle.revents == 0);
  struct pollfd bad = {63, POLLIN, 0};
  CHECK(poll(&bad, 1, 0) == 1 && (bad.revents & POLLNVAL) != 0);
  /* sendmsg/recvmsg + writev/readv. */
  struct iovec iov[2] = {{(void *)"ab", 2}, {(void *)"cd", 2}};
  struct msghdr msg;
  memset(&msg, 0, sizeof(msg));
  msg.msg_iov = iov;
  msg.msg_iovlen = 2;
  CHECK(sendmsg(sv[0], &msg, 0) == 4);
  char part1[2], part2[2];
  struct iovec riov[2] = {{part1, 2}, {part2, 2}};
  memset(&msg, 0, sizeof(msg));
  msg.msg_iov = riov;
  msg.msg_iovlen = 2;
  CHECK(recvmsg(sv[1], &msg, 0) == 4 && memcmp(part1, "ab", 2) == 0 &&
        memcmp(part2, "cd", 2) == 0);
  CHECK(writev(sv[0], iov, 2) == 4 && readv(sv[1], riov, 2) == 4);
  close(sv[0]);
  close(sv[1]);

  /* pipe() is a socketpair. */
  int pipefd[2] = {-1, -1};
  CHECK(pipe(pipefd) == 0 &&
        write(pipefd[1], msg1, sizeof(msg1)) == (ssize_t)sizeof(msg1) &&
        read(pipefd[0], buf, sizeof(msg1)) == (ssize_t)sizeof(msg1));
  close(pipefd[0]);
  close(pipefd[1]);

  /* Honest errors. */
  errno = 0;
  CHECK(socket(AF_UNIX, SOCK_STREAM, 0) == -1 && errno == EAFNOSUPPORT);
  errno = 0;
  CHECK(send(-1, msg1, sizeof(msg1), 0) == -1 && errno == EBADF);
  int file_fd = open("/Storage Card/host_socket_test.txt",
                     O_WRONLY | O_CREAT | O_TRUNC, 0644);
  CHECK(file_fd >= 0);
  errno = 0;
  CHECK(send(file_fd, msg1, sizeof(msg1), 0) == -1 && errno == ENOTSOCK);
  /* select on a regular file is immediately ready. */
  FD_ZERO(&rfds);
  FD_SET(file_fd, &rfds);
  struct timeval zero2 = {0, 0};
  CHECK(select(file_fd + 1, NULL, &rfds, NULL, &zero2) == 1 &&
        FD_ISSET(file_fd, &rfds));
  close(file_fd);

  /* select with more sockets than the device ws2 fd_set holds
   * (64): chunked polling must still find the ready one past the
   * 64th, where the old code silently dropped it. */
  {
    enum { PAIRS = 70 };
    static int pairs[PAIRS][2];
    int made = 0;
    for (int i = 0; i < PAIRS; ++i) {
      if (socketpair(AF_INET, SOCK_STREAM, 0, pairs[i]) != 0)
        break;
      ++made;
    }
    CHECK(made == PAIRS);
    if (made == PAIRS) {
      CHECK(write(pairs[PAIRS - 1][0], "z", 1) == 1);
      FD_ZERO(&rfds);
      int maxfd = -1;
      for (int i = 0; i < PAIRS; ++i) {
        FD_SET(pairs[i][1], &rfds);
        if (pairs[i][1] > maxfd)
          maxfd = pairs[i][1];
      }
      struct timeval two = {2, 0};
      int rc = select(maxfd + 1, &rfds, NULL, NULL, &two);
      CHECK(rc >= 1 && FD_ISSET(pairs[PAIRS - 1][1], &rfds));
      /* Idle large set times out instead of hanging. */
      char drain[4];
      CHECK(read(pairs[PAIRS - 1][1], drain, 1) == 1);
      FD_ZERO(&rfds);
      for (int i = 0; i < PAIRS; ++i)
        FD_SET(pairs[i][1], &rfds);
      struct timeval brief = {0, 100000};
      CHECK(select(maxfd + 1, &rfds, NULL, NULL, &brief) == 0);
    }
    for (int i = 0; i < made; ++i) {
      close(pairs[i][0]);
      close(pairs[i][1]);
    }
  }

  printf("host_socket_test fails=%d\n", fails);
  return fails != 0;
}
