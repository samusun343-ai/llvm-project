#ifndef LLVM_LIBC_SRC_MQUEUE_MQ_TIMEDRECEIVE_H
#define LLVM_LIBC_SRC_MQUEUE_MQ_TIMEDRECEIVE_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
typedef int mqd_t;
struct timespec;
long mq_timedreceive(mqd_t mqdes, char *msg_ptr, unsigned msg_len, unsigned *msg_prio, const struct timespec *abs_timeout);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_MQUEUE_MQ_TIMEDRECEIVE_H
