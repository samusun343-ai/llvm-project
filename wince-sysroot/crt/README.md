# crt0（Phase 1b）

`armv5te-unknown-wince` 用プロセス起動コード。設計は
`design/next-stage.md` 2章に従う。Microsoft公式SDK/ROM/PBは参照していない。

## ファイル

| ファイル | 内容 |
|---|---|
| `wince_api.h` | crt/libc-minが直接呼ぶcoredll入口の最小宣言。ordinalはコメントのみ（実バインドは生成def由来import lib） |
| `crt_internal.h` | crt0⇔libc契約（`__wince_libc_init/fini`、`__wince_exit_process`） |
| `crt0.c` | 共通起動：exidx順序検証→argv構築→libc初期化→`.CRT$XIA..XIZ`→`.CRT$XCA..XCZ`→main/WinMain→`.CRT$XPA..XPZ`→atexit/stdio→`.CRT$XTA..XTZ`→終了コードをローダへ返す |
| `crt0_main.c` / `crt0_winmain.c` | `mainCRTStartup` / `WinMainCRTStartup`。別オブジェクト＋crt0.cのmain/WinMain weak参照で、mainのみ／WinMainのみのプログラムで他方を要求しない。driverがentryを選ぶ |
| `argv.c` | argv[0]=GetModuleFileNameW、以降=GetCommandLineWをWindows引用規則で分割しUTF-8化 |
| `delayimp.c` | delay-load helper `__delayLoadHelper2`（descriptor/INT解釈、ordinal/名前解決、スピンロック、失敗はweakフック`__wince_delay_load_failure`→abort、例外を投げない）。delay-loadを使わないプログラムには引き込まれない。設計は `design/delayload.md` |
| `utfconv.c/.h` | UTF-16⇔UTF-8自前変換（サロゲート対応、不正はU+FFFD）。libc全体の境界変換に共用 |
| `ehabi_personality_stub.c` | 暫定。`__aeabi_unwind_cpp_pr0/1/2`→abort。crt archiveには入れず、`../build-hello.sh` が明示リンク。libunwind（Phase 1d-4）着地で外す |

helloリンク（`../hello.c`＋`../coredll.def`＋`../build-hello.sh`）の
詳細はサンドボックス側 `design/hello-link.md`。coredll.defは
crt+libc-minの未定義シンボル閉包から出した24件のみ。

## デバイスAPI存在確認（2026-12-12、生成coredll.def読み取り参照、ordinalのみ）

存在する（使うもの）: GetCommandLineW @1231、GetModuleFileNameW @537、
GetModuleHandleW @1177、TerminateProcess @544、ExitThread @6、
GetLastError @516、SetLastError @517、VirtualAlloc @524、VirtualFree @525、
CreateFileW @168、ReadFile @170、WriteFile @171、CloseHandle @553、
SetFilePointer @173、GetFileSize @172、FlushFileBuffers @175、
DeleteFileW @165、MoveFileW @163、CreateDirectoryW @160、
RemoveDirectoryW @161、GetFileAttributesW @166、FindFirstFileW @167、
FindNextFileW @181、FindClose @180、InitializeCriticalSection @2、
DeleteCriticalSection @3、EnterCriticalSection @4、LeaveCriticalSection @5、
InterlockedExchange @12、InterlockedCompareExchange @1492、
CreateThread @492、WaitForSingleObject @497、CreateEventW @495、
EventModify @494（SetEventは無い。setは引数3）、CreateSemaphoreW @1238、
ReleaseSemaphore @1239、Sleep @496、GetTickCount @535、
OutputDebugStringW @541、HeapAlloc @46等ヒープ系 @44-50、
LoadLibraryW @528、FreeLibrary @529、GetProcAddressW @530、
GetProcAddressA @1230、RaiseException @543、QueryPerformanceCounter @538、
WideCharToMultiByte @197、MultiByteToWideChar @196（依存はしない）、
TlsGetValue @15、TlsSetValue @16、rand_s @2655。

**存在しない**（全生成defを検索）: ExitProcess、TlsAlloc、TlsFree、
GetCurrentProcessId、GetCurrentThreadId、GetProcAddress（無印）、
GetStdHandle/SetStdHandle、FormatMessageA、FlsAlloc、INIT_ONCE/SRWLOCK系、
CryptGenRandom、OutputDebugStringA、GetCommandLineA、DebugBreak。

## この不在への対処

- **終了**: 主経路はentryからのreturn（crt0が終了コードをローダへ返す）。
  プログラム内 `exit()` は `libc-min/src/exit.c` の
  `__wince_exit_process` が TerminateProcess((HANDLE)-1) →
  ExitThread → RaiseException の順で試す。**どれが実際にプロセスを
  終了させ終了コードが伝わるかは未実測**。最初のQEMU実行で確定し、
  死んだ段を削除すること。
- **TLS/errno**: スロット確保手段が未確認のためerrnoは当面プロセス
  全体で1セル（スレッド非安全、明記済み）。emutls/pthread（Phase 2b）は
  TlsGetValue/SetValueのインデックス入手方法を実測してから。
- **stdio**: 標準ハンドルが無いので fd0=EOF、fd1/2=OutputDebugStringW
  既定。`__wince_stdio_set_file()` でファイルへ差し替え可能（QEMU結果
  ファイル用）。

## 未確認・要実測

1. exit()経路（上記）。return経路で終了コードが親に伝わるかも含む。
2. GenericARM+COFFで静的初期化子が本当に `.CRT$XCU` に出るか（CI実測）。
   出ない場合は番兵セクション名だけ差し替え。
3. `__exidx_start/__exidx_end` をLLD COFFが定義するか（Phase 1d）。
   crt0はweak参照で順序検証のみ行い `__wince_exidx_state` に記録
   （-1無し/0未ソート/1ソート済）。未ソート時のコピー＋prel31再計算は1d。
4. CRITICAL_SECTION実サイズ（現状64バイト確保、wince_api.h）。
5. GetModuleHandleW(NULL)が自モジュールを返すか、コマンドラインに
   プログラム名が含まれる起動形態があるか。
6. スタックサイズ／拡張方式（chkstk要否）。

## 検証（ホスト、2026-12-12）

- 全15ファイル（crt 5＋libc-min 10）を
  `clang-18 -target armv5te-none-eabi -march=armv5te -marm
  -mfloat-abi=soft -ffreestanding -fshort-wchar -fno-builtin
  -Wall -Wextra` でコンパイル、警告なし。実ターゲット
  `armv5te-unknown-wince` での検証はCI（親担当）待ち。
- 未定義シンボルは coredll API＋main/WinMain＋`__aeabi_uidiv`/
  `__aeabi_uldivmod`（builtins担当）のみで、集合内で閉じている。
- crt0.oに `.CRT$XIA` 等8セクションと `.ARM.exidx` が出ること、
  Cのみではpersonality参照が出ないことを確認。
- `libc-min/tests/host_test.c` でUTF変換・argv分割・malloc・strtol/envを
  ホスト実行しPASS（デバイス挙動の証明ではない）。
- QEMU実行は未実施（担当外）。
- helloリンク準備（同日）: 全17ファイル（crt 6＋libc-min 10＋hello）を
  armv5te-none-eabiで警告なしコンパイルし、未定義閉包が
  `../coredll.def` 24件＋builtins除算5件＋weakのみで閉じることを確認。
  COFF代替リンク（armv7-windows-msvc＋dlltool生成import lib）でも
  24 ordinal全importを確認。実ターゲットリンクはCI待ち。
