/* linux/io_uring.h -- WinCE POSIX completion surface (handwritten sysroot
 * extension header; upstream llvm-libc has no yaml for this).
 * io_uring [Emulated, ring + pool].
 * Classification and limits: see posix2.h in the OS layer and
 * CHANGES.md.  Nothing here returns ENOSYS as a final state. */
#ifndef WINCE_EXT_LINUX_IO_URING_H
#define WINCE_EXT_LINUX_IO_URING_H
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
/* User-space SQ/CQ rings with the real layouts.  mmap the ring fd
 * at IORING_OFF_SQ_RING / IORING_OFF_CQ_RING / IORING_OFF_SQES to
 * get the ring memory.  Execution is a worker pool; ordering is
 * per IOSQE_IO_LINK chain, not device ordering. */
#define IORING_OFF_SQ_RING 0
#define IORING_OFF_CQ_RING 0x8000000
#define IORING_OFF_SQES 0x10000000
#define IORING_SETUP_SQPOLL 2
#define IORING_ENTER_GETEVENTS 1
#define IORING_ENTER_SQ_WAKEUP 2
#define IOSQE_FIXED_FILE 1
#define IOSQE_IO_DRAIN 2
#define IOSQE_IO_LINK 4
#define IOSQE_IO_HARDLINK 8
#define IOSQE_ASYNC 16
#define IORING_REGISTER_BUFFERS 0
#define IORING_UNREGISTER_BUFFERS 1
#define IORING_REGISTER_FILES 2
#define IORING_UNREGISTER_FILES 3
#define IORING_REGISTER_EVENTFD 4
#define IORING_UNREGISTER_EVENTFD 5
#define IORING_REGISTER_PROBE 6
enum io_uring_op {
  IORING_OP_NOP, IORING_OP_READV, IORING_OP_WRITEV, IORING_OP_FSYNC,
  IORING_OP_READ_FIXED, IORING_OP_WRITE_FIXED, IORING_OP_POLL_ADD,
  IORING_OP_POLL_REMOVE, IORING_OP_SYNC_FILE_RANGE, IORING_OP_SENDMSG,
  IORING_OP_RECVMSG, IORING_OP_TIMEOUT, IORING_OP_TIMEOUT_REMOVE,
  IORING_OP_ACCEPT, IORING_OP_ASYNC_CANCEL, IORING_OP_LINK_TIMEOUT,
  IORING_OP_CONNECT, IORING_OP_FALLOCATE, IORING_OP_OPENAT,
  IORING_OP_CLOSE, IORING_OP_FILES_UPDATE, IORING_OP_STATX,
  IORING_OP_READ, IORING_OP_WRITE, IORING_OP_FADVISE,
  IORING_OP_MADVISE, IORING_OP_SEND, IORING_OP_RECV,
  IORING_OP_OPENAT2, IORING_OP_EPOLL_CTL, IORING_OP_SPLICE,
  IORING_OP_PROVIDE_BUFFERS, IORING_OP_REMOVE_BUFFERS
};
struct io_sqring_offsets {
  uint32_t head, tail, ring_mask, ring_entries, flags, dropped, array;
  uint32_t resv1, resv2;
};
struct io_cqring_offsets {
  uint32_t head, tail, ring_mask, ring_entries, overflow, cqes, flags;
  uint32_t resv1, resv2;
};
struct io_uring_params {
  uint32_t sq_entries, cq_entries, flags, sq_thread_cpu, sq_thread_idle;
  uint32_t features, wq_fd, resv[3];
  struct io_sqring_offsets sq_off;
  struct io_cqring_offsets cq_off;
};
struct io_uring_sqe {
  uint8_t opcode, flags;
  uint16_t ioprio;
  int32_t fd;
  uint64_t off;
  uint64_t addr;
  uint32_t len, op_flags;
  uint64_t user_data;
  uint16_t buf_index, personality;
  int32_t splice_fd_in;
  uint64_t __pad2[2];
};
struct io_uring_cqe {
  uint64_t user_data;
  int32_t res;
  uint32_t flags;
};
int io_uring_setup(unsigned entries, struct io_uring_params *params);
int io_uring_enter(int fd, unsigned to_submit, unsigned min_complete,
                   unsigned flags, void *sig);
int io_uring_register(int fd, unsigned opcode, void *arg, unsigned nr_args);

#ifdef __cplusplus
}
#endif
#endif /* WINCE_EXT_LINUX_IO_URING_H */
