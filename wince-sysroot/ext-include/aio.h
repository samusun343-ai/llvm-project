/* aio.h -- WinCE POSIX completion surface (handwritten sysroot
 * extension header; upstream llvm-libc has no yaml for this).
 * aio_* [Emulated, thread pool].  sigevent layout is shared with mqueue.h.
 * Classification and limits: see posix2.h in the OS layer and
 * CHANGES.md.  Nothing here returns ENOSYS as a final state. */
#ifndef WINCE_EXT_AIO_H
#define WINCE_EXT_AIO_H
#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <time.h>
/* Thread-pool aio over pread/pwrite/fsync.  The aiocb tail word is
 * implementation state; zero-initialise the struct before use. */
struct sigevent {
  int sigev_notify;
  int sigev_signo;
  void *sigev_value;
  void (*sigev_notify_function)(void *);
  void *sigev_notify_attributes;
};
#define SIGEV_NONE 0
#define SIGEV_SIGNAL 1
#define SIGEV_THREAD 2
struct aiocb {
  int aio_fildes;
  int aio_lio_opcode;
  int aio_reqprio;
  volatile void *aio_buf;
  size_t aio_nbytes;
  int64_t aio_offset;
  struct sigevent aio_sigevent;
  void *__state;
};
#define LIO_READ 0
#define LIO_WRITE 1
#define LIO_NOP 2
#define LIO_WAIT 0
#define LIO_NOWAIT 1
#define AIO_CANCELED 0
#define AIO_NOTCANCELED 1
#define AIO_ALLDONE 2
int aio_read(struct aiocb *aiocbp);
int aio_write(struct aiocb *aiocbp);
int aio_fsync(int op, struct aiocb *aiocbp);
int aio_error(const struct aiocb *aiocbp);
ssize_t aio_return(struct aiocb *aiocbp);
int aio_cancel(int fd, struct aiocb *aiocbp);
int aio_suspend(const struct aiocb *const list[], int nent,
                const struct timespec *timeout);
int lio_listio(int mode, struct aiocb *const list[], int nent,
               struct sigevent *sig);

#ifdef __cplusplus
}
#endif
#endif /* WINCE_EXT_AIO_H */
