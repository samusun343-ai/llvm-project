#ifndef LLVM_LIBC_SRC_MQUEUE_MQ_CLOSE_H
#define LLVM_LIBC_SRC_MQUEUE_MQ_CLOSE_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
typedef int mqd_t;
int mq_close(mqd_t mqdes);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_MQUEUE_MQ_CLOSE_H
