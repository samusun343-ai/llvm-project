/* linux/perf_event.h -- WinCE POSIX completion surface (handwritten sysroot
 * extension header; upstream llvm-libc has no yaml for this).
 * perf_event_open [Partial, timer sampling].
 * Classification and limits: see posix2.h in the OS layer and
 * CHANGES.md.  Nothing here returns ENOSYS as a final state. */
#ifndef WINCE_EXT_LINUX_PERF_EVENT_H
#define WINCE_EXT_LINUX_PERF_EVENT_H
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
/* Timer-sampling thread + software counters, mmap ring of
 * PERF_RECORD_* records.  No PMU: PERF_TYPE_HARDWARE maps to the
 * timer counter, TRACEPOINT/HW_CACHE/RAW/BREAKPOINT fail EINVAL. */
#define PERF_TYPE_HARDWARE 0
#define PERF_TYPE_SOFTWARE 1
#define PERF_TYPE_TRACEPOINT 2
#define PERF_TYPE_HW_CACHE 3
#define PERF_TYPE_RAW 4
#define PERF_TYPE_BREAKPOINT 5
#define PERF_COUNT_HW_CPU_CYCLES 0
#define PERF_COUNT_HW_INSTRUCTIONS 1
#define PERF_COUNT_SW_CPU_CLOCK 0
#define PERF_COUNT_SW_TASK_CLOCK 1
#define PERF_COUNT_SW_PAGE_FAULTS 2
#define PERF_COUNT_SW_CONTEXT_SWITCHES 3
#define PERF_RECORD_MMAP 1
#define PERF_RECORD_EXIT 4
#define PERF_RECORD_SAMPLE 9
#define PERF_SAMPLE_IP (1ULL << 0)
#define PERF_SAMPLE_TIME (1ULL << 2)
#define PERF_FORMAT_TOTAL_TIME_ENABLED (1ULL << 0)
#define PERF_FORMAT_TOTAL_TIME_RUNNING (1ULL << 1)
struct perf_event_attr {
  uint32_t type, size;
  uint64_t config, sample_period, sample_type, read_format;
  uint64_t flags;
  uint32_t wakeup_events, bp_type;
  uint64_t bp_addr, bp_len;
  uint64_t branch_sample_type, sample_regs_user, sample_stack_user;
  int32_t clockid;
  uint64_t sample_regs_intr, aux_watermark;
  uint16_t sample_max_stack;
  uint16_t __reserved_2;
  uint32_t aux_sample_size;
  uint32_t __reserved_3;
};
struct perf_event_mmap_page {
  uint32_t version, compat_version, lock, index;
  int64_t offset;
  uint64_t time_enabled, time_running;
  uint64_t capabilities;
  uint16_t pmc_width;
  uint16_t time_shift;
  uint32_t time_mult;
  uint64_t time_offset;
  uint64_t time_zero;
  uint32_t size;
  uint32_t __reserved_1;
  uint64_t time_cycles, time_mask;
  uint8_t __reserved[928];
  uint64_t data_head, data_tail, data_offset, data_size;
  uint64_t aux_head, aux_tail, aux_offset, aux_size;
};
int perf_event_open(struct perf_event_attr *attr, int pid, int cpu,
                    int group_fd, unsigned long flags);

#ifdef __cplusplus
}
#endif
#endif /* WINCE_EXT_LINUX_PERF_EVENT_H */
