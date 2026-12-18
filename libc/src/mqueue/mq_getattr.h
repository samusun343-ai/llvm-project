#ifndef LLVM_LIBC_SRC_MQUEUE_MQ_GETATTR_H
#define LLVM_LIBC_SRC_MQUEUE_MQ_GETATTR_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
typedef int mqd_t;
struct mq_attr;
int mq_getattr(mqd_t mqdes, struct mq_attr *mqstat);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_MQUEUE_MQ_GETATTR_H
