#ifndef LLVM_LIBC_SRC_MQUEUE_MQ_NOTIFY_H
#define LLVM_LIBC_SRC_MQUEUE_MQ_NOTIFY_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
typedef int mqd_t;
struct sigevent;
int mq_notify(mqd_t mqdes, const struct sigevent *notification);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_MQUEUE_MQ_NOTIFY_H
