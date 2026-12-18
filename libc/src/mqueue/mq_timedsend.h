#ifndef LLVM_LIBC_SRC_MQUEUE_MQ_TIMEDSEND_H
#define LLVM_LIBC_SRC_MQUEUE_MQ_TIMEDSEND_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
typedef int mqd_t;
struct timespec;
int mq_timedsend(mqd_t mqdes, const char *msg_ptr, unsigned msg_len, unsigned msg_prio, const struct timespec *abs_timeout);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_MQUEUE_MQ_TIMEDSEND_H
