# 最小libc（Phase 1b、LLVM libc置換前提）

hello＋argv表示＋atexit順序＋ファイル書き出し（next-stage.md Phase 1b
合格条件）を通すための最小実装。**恒久libcではない。** Phase 1cで
LLVM libc fullbuild（`libc/config/wince`）へ置換する。

## LLVM libcへの置換境界

- 公開入口（malloc/open/printf等）は標準シグネチャのみ。置換時は
  LLVM libcのentrypointがこれらを提供し、このディレクトリは削除。
- OS依存部は以下に閉じている。Phase 1cではこれらが
  `src/__support/OSUtil/wince/` とFileバックエンドへ移る:
  - `src/file.c` fdテーブル・パス変換・cwdエミュレーション
  - `src/errno.c` GetLastError→errno変換表
  - `src/exit.c` プロセス終了（ExitProcess不在への対処、crt/README参照）
  - `src/init.c` crt0契約（`__wince_libc_init/fini`）。LLVM libc側が
    同名入口を提供すればcrt0は無変更
  - `../crt/utfconv.c` UTF-16⇔UTF-8境界変換
  - `src/malloc.c` VirtualAlloc上のアロケータ（LLVM libcの
    allocator backingとして流用可、または置換）
- OS非依存部（string/ctype/stdlib変換/stdio整形）はLLVM libc資産で
  置き換わる前提の使い捨て。正確さ優先の素朴実装。

## 内容

| ファイル | 内容 |
|---|---|
| `include/` | errno/stdlib/string/stdio/fcntl/unistd/ctype。既存bootstrap `../include/*.h` の上位互換。使用時はこのincludeを先に置く |
| `src/malloc.c` | VirtualAllocアリーナ（256KiB）＋境界タグ合体、64KiB超は専用領域。calloc/realloc/aligned_alloc/posix_memalign。CRITICAL_SECTIONで保護、libc初期化前でも呼べる |
| `src/string.c` | memcpy系・文字列系（-fno-builtin必須）。__aeabi_mem*はbuiltins担当で二重定義なし |
| `src/file.c` | fd表64、open/read/write/close/lseek/unlink/access/getcwd/chdir。内部UTF-8→境界UTF-16、`/`→`\`、cwdは実行ファイルの場所で初期化 |
| `src/stdio.c` | fopen/fread/fwrite/fseek、fputc/fputs/puts、printf系（%d%u%x%o%c%s%p、l/ll/z、幅・精度。%fは未対応を明示出力、scanf無し）。512B書込みバッファ |
| `src/atexit.c` | atexit/__cxa_atexit同一リスト逆順実行（256件）、__dso_handle |
| `src/exit.c` | exit/_Exit/abort。終了経路はcrt/README参照 |
| `src/errno.c` | errno thread_localセル（emutls経由、Phase 2bでスレッド毎化）＋変換表 |
| `src/pthread.c` | pthread層（Phase 2b、design/pthread.md）。mutex/cond/rwlock/once/key/create/join、emutlsスタック範囲登録 |
| `src/stdlib.c` | 環境変数表（初期空）、strtol系、atoi/abs系 |
| `src/ctype.c` | Cロケール分類 |
| `include/signal.h` `setjmp.h` `io.h` `windows.h` `sys/ioctl.h` `sys/file.h` `sys/wait.h` | OSS実ビルド検証（design/oss.md）で追加した一般形の面。signalは同期raiseのみ、setjmpはARM asm、io.hはMSVC互換名、windows.hは存在確認済み入口だけのクリーンルーム最小面、record lock/flockはプロセス内のみ |
| `tests/host_test.c` | ホスト実行ロジックテスト（WinCE用ではない） |
| `tests/host_pthread_test.c` | pthread層ホスト機能テスト（WinCEシム上、WinCE用ではない） |

## 既知の制限（意図的）

- atexit登録はロックなし。stdio/file層は無ロック（単一スレッド前提、Phase 2b後段）。
- lseekは32bitオフセットのみ。`..`正規化なし（OSが解決するか未実測）。
- printf %f未対応、scanf無し、ロケールはCのみ、時刻・数学関数無し。
- fd表は固定64、atexit 256件上限（超過は失敗を返す）。
- renameはMoveFileW @163（存在確認済み）。

## ビルド時の注意

- 全ファイル `-fno-builtin`（string.cの自己再帰回避）。
- include順: `libc-min/include` → bootstrap `include`（後者は
  compiler-rt用に残す）。実ターゲットでは `__WINCE__` 定義で
  `wince_api.h` のdllimportが有効化される。
- リンク順想定: crt0_*.o、crt0.o、argv.o、utfconv.o、libc-min一式、
  libclang_rt.builtins.a、coredll import lib。
