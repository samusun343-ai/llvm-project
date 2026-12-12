/* WinCE EHABI smoke: C frames must get .exidx entries (synchronous
 * unwind tables are the WinCE default) so C++ exceptions can pass
 * through them. The section attributes deliberately put the
 * first-defined function after the second-defined one in .text
 * (partial sections are ordered by name), so the .exidx entries are
 * out of order before the linker's sortExidxTable() runs. */
volatile int ehabi_sink;

__attribute__((section(".text$z"), noinline)) int ehabi_c_z(int x) {
  int buf[8];
  for (int i = 0; i < 8; i++)
    buf[i] = x + i;
  ehabi_sink = buf[7];
  return buf[0] + buf[7];
}

__attribute__((section(".text$a"), noinline)) int ehabi_c_a(int x) {
  int buf[4];
  for (int i = 0; i < 4; i++)
    buf[i] = x * (i + 1);
  ehabi_sink = buf[3];
  return buf[0] + buf[3];
}

/* Leaf function: compact-model inline entry (or cantunwind if the
 * unwind-table default regresses). */
__attribute__((noinline)) int ehabi_c_leaf(int x) { return x + 1; }
