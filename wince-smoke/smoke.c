// Phase 0 smoke test: coredll ordinal imports, no CRT.
// Sleep @496 / GetTickCount @535 are coredll ordinals on the target device.
__declspec(dllimport) void Sleep(unsigned long);
__declspec(dllimport) unsigned long GetTickCount(void);
int WinMainCRTStartup(void) {
  Sleep(1);
  return (int)GetTickCount();
}
