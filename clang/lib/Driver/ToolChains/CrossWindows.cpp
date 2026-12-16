//===-- CrossWindows.cpp - Cross Windows Tool Chain -----------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "CrossWindows.h"
#include "clang/Driver/CommonArgs.h"
#include "clang/Driver/Compilation.h"
#include "clang/Driver/Driver.h"
#include "clang/Driver/SanitizerArgs.h"
#include "clang/Driver/Types.h"
#include "clang/Options/Options.h"
#include "llvm/Option/ArgList.h"
#include "llvm/Support/Path.h"

using namespace clang::driver;
using namespace clang::driver::toolchains;

using llvm::opt::ArgList;
using llvm::opt::ArgStringList;

void tools::CrossWindows::Assembler::ConstructJob(
    Compilation &C, const JobAction &JA, const InputInfo &Output,
    const InputInfoList &Inputs, const ArgList &Args,
    const char *LinkingOutput) const {
  claimNoWarnArgs(Args);
  const auto &TC =
      static_cast<const toolchains::CrossWindowsToolChain &>(getToolChain());
  ArgStringList CmdArgs;
  const char *Exec;

  switch (TC.getArch()) {
  default:
    llvm_unreachable("unsupported architecture");
  case llvm::Triple::arm:
  case llvm::Triple::thumb:
  case llvm::Triple::aarch64:
    break;
  case llvm::Triple::x86:
    CmdArgs.push_back("--32");
    break;
  case llvm::Triple::x86_64:
    CmdArgs.push_back("--64");
    break;
  }

  Args.AddAllArgValues(CmdArgs, options::OPT_Wa_COMMA, options::OPT_Xassembler);

  CmdArgs.push_back("-o");
  CmdArgs.push_back(Output.getFilename());

  for (const auto &Input : Inputs)
    CmdArgs.push_back(Input.getFilename());

  const std::string Assembler = TC.GetProgramPath("as");
  Exec = Args.MakeArgString(Assembler);

  C.addCommand(std::make_unique<Command>(JA, *this, ResponseFileSupport::None(),
                                         Exec, CmdArgs, Inputs, Output));
}

void tools::CrossWindows::Linker::ConstructJob(
    Compilation &C, const JobAction &JA, const InputInfo &Output,
    const InputInfoList &Inputs, const ArgList &Args,
    const char *LinkingOutput) const {
  const auto &TC =
      static_cast<const toolchains::CrossWindowsToolChain &>(getToolChain());
  const llvm::Triple &T = TC.getTriple();
  const Driver &D = TC.getDriver();
  SmallString<128> EntryPoint;
  ArgStringList CmdArgs;
  const char *Exec;

  // Silence warning for "clang -g foo.o -o foo"
  Args.ClaimAllArgs(options::OPT_g_Group);
  // and "clang -emit-llvm foo.o -o foo"
  Args.ClaimAllArgs(options::OPT_emit_llvm);
  // and for "clang -w foo.o -o foo"
  Args.ClaimAllArgs(options::OPT_w);
  // Other warning options are already handled somewhere else.

  if (!D.SysRoot.empty())
    CmdArgs.push_back(Args.MakeArgString("--sysroot=" + D.SysRoot));

  if (Args.hasArg(options::OPT_pie))
    CmdArgs.push_back("-pie");
  if (Args.hasArg(options::OPT_rdynamic))
    CmdArgs.push_back("-export-dynamic");
  if (Args.hasArg(options::OPT_s))
    CmdArgs.push_back("--strip-all");

  CmdArgs.push_back("-m");
  switch (TC.getArch()) {
  default:
    D.Diag(diag::err_target_unknown_triple) << TC.getEffectiveTriple().str();
    break;
  case llvm::Triple::arm:
  case llvm::Triple::thumb:
    // The emulation name only selects the ARMNT machine type in LLD.
    // WinCE semantics (ARM-mode entry/thunks) are keyed off the
    // windowsce subsystem, passed below.
    CmdArgs.push_back("thumb2pe");
    break;
  case llvm::Triple::aarch64:
    CmdArgs.push_back("arm64pe");
    break;
  case llvm::Triple::x86:
    CmdArgs.push_back("i386pe");
    EntryPoint.append("_");
    break;
  case llvm::Triple::x86_64:
    CmdArgs.push_back("i386pep");
    break;
  }

  const bool IsWinCE = T.isOSWinCE();
  const bool NoStdLib = Args.hasArg(options::OPT_nostdlib);
  const bool NoStartFiles = Args.hasArg(options::OPT_nostartfiles);

  // clang-cl mode with the WinCE + Microsoft C++ ABI triple:
  // translate the MSVC linker spellings that reach this
  // GNU-style (lld MinGW driver) link line.  /LD and /link
  // /DLL select a DLL, /link options are mapped to their lld
  // equivalents below, and anything unrecognised is an error
  // rather than silently dropped.  Desktop-only options with
  // no WinCE meaning (/DEBUG, /OPT:REF, /INCREMENTAL:NO,
  // /MANIFEST, /SAFESEH, ...) are claimed and ignored: they
  // request desktop loader/debug features, not code or library
  // selection, so ignoring them cannot change what the program
  // links against.  /SUBSYSTEM values other than windowsce are
  // rejected: WinCE has no console/windows subsystem split.
  const bool IsCLWinCE = IsWinCE && D.IsCLMode();
  bool LinkShared = false;
  bool LinkNoDefaultLibs = false;
  ArgStringList LinkLibPathArgs;
  ArgStringList LinkOverrideArgs;
  ArgStringList LinkInputArgs;
  if (IsCLWinCE) {
    Args.ClaimAllArgs(options::OPT__SLASH_LD);
    Args.ClaimAllArgs(options::OPT__SLASH_LDd);
    for (const std::string &Value :
         Args.getAllArgValues(options::OPT__SLASH_link)) {
      StringRef S(Value);
      // GNU-style spellings pass through: -L before the inputs,
      // everything else with the inputs.
      if (S.starts_with("-L")) {
        LinkLibPathArgs.push_back(Args.MakeArgString(S));
        continue;
      }
      if (S.starts_with("-")) {
        LinkInputArgs.push_back(Args.MakeArgString(S));
        continue;
      }
      if (!S.starts_with("/")) {
        // Plain input file (foo.lib, foo.obj, path/to/foo.def).
        LinkInputArgs.push_back(Args.MakeArgString(S));
        continue;
      }
      StringRef Name = S.drop_front();
      StringRef OptValue;
      // MSVC linker options take either ':' or '=' before the
      // value (/OUT:foo.exe, /OUT=foo.exe).
      size_t Sep = Name.find_first_of(":=");
      bool HasValue = Sep != StringRef::npos;
      if (HasValue) {
        OptValue = Name.drop_front(Sep + 1);
        Name = Name.take_front(Sep);
      }
      auto Unsupported = [&]() {
        D.Diag(diag::err_drv_unsupported_opt_for_target)
            << S.str() << T.str();
      };
      if (Name.equals_insensitive("LIBPATH") && HasValue) {
        // /LIBPATH: takes a semicolon-separated directory list.
        SmallVector<StringRef, 4> Dirs;
        OptValue.split(Dirs, ';', /*MaxSplit=*/-1, /*KeepEmpty=*/false);
        for (StringRef Dir : Dirs)
          LinkLibPathArgs.push_back(Args.MakeArgString("-L" + Dir));
      } else if (Name.equals_insensitive("OUT") && HasValue) {
        LinkOverrideArgs.push_back("-o");
        LinkOverrideArgs.push_back(Args.MakeArgString(OptValue));
      } else if (Name.equals_insensitive("ENTRY") && HasValue) {
        LinkOverrideArgs.push_back("--entry");
        LinkOverrideArgs.push_back(Args.MakeArgString(OptValue));
      } else if (Name.equals_insensitive("IMPLIB") && HasValue) {
        LinkOverrideArgs.push_back(
            Args.MakeArgString("--out-implib=" + OptValue));
      } else if (Name.equals_insensitive("SUBSYSTEM") && HasValue) {
        StringRef Sub = OptValue.split(',').first;
        StringRef Ver = OptValue.split(',').second;
        if (!Sub.equals_insensitive("windowsce")) {
          Unsupported();
        } else {
          LinkOverrideArgs.push_back("--subsystem");
          LinkOverrideArgs.push_back(Args.MakeArgString(
              "windowsce:" + (Ver.empty() ? StringRef("6.0") : Ver)));
        }
      } else if (Name.equals_insensitive("STACK") && HasValue) {
        LinkOverrideArgs.push_back("--stack");
        LinkOverrideArgs.push_back(Args.MakeArgString(OptValue));
      } else if (Name.equals_insensitive("HEAP") && HasValue) {
        LinkOverrideArgs.push_back("--heap");
        LinkOverrideArgs.push_back(Args.MakeArgString(OptValue));
      } else if (Name.equals_insensitive("BASE") && HasValue) {
        LinkOverrideArgs.push_back("--image-base");
        LinkOverrideArgs.push_back(Args.MakeArgString(OptValue));
      } else if (Name.equals_insensitive("DEF") && HasValue) {
        LinkInputArgs.push_back(Args.MakeArgString(OptValue));
      } else if (Name.equals_insensitive("DEFAULTLIB") && HasValue) {
        if (OptValue.contains('/') || OptValue.contains('\\')) {
          LinkInputArgs.push_back(Args.MakeArgString(OptValue));
        } else {
          StringRef Lib = OptValue;
          if (Lib.ends_with_insensitive(".lib"))
            Lib = Lib.drop_back(4);
          LinkInputArgs.push_back(Args.MakeArgString("-l" + Lib));
        }
      } else if (Name.equals_insensitive("NODEFAULTLIB")) {
        if (!HasValue) {
          LinkNoDefaultLibs = true;
        } else if (OptValue.equals_insensitive("libcmt") ||
                   OptValue.equals_insensitive("libcmtd") ||
                   OptValue.equals_insensitive("msvcrt") ||
                   OptValue.equals_insensitive("msvcrtd") ||
                   OptValue.equals_insensitive("oldnames")) {
          // Desktop CRT defaults are never added for WinCE, so
          // excluding them is already satisfied.
        } else {
          D.Diag(diag::warn_drv_unused_argument) << S.str();
        }
      } else if (Name.equals_insensitive("DLL")) {
        LinkShared = true;
      } else if (Name.equals_insensitive("MACHINE") && HasValue) {
        if (!OptValue.equals_insensitive("ARM") &&
            !OptValue.equals_insensitive("THUMB") &&
            !OptValue.equals_insensitive("ARMNT"))
          Unsupported();
      } else if (Name.equals_insensitive("EXPORT") && HasValue) {
        LinkInputArgs.push_back("--export");
        LinkInputArgs.push_back(Args.MakeArgString(OptValue));
      } else if (Name.equals_insensitive("INCLUDE") && HasValue) {
        LinkInputArgs.push_back("--undefined");
        LinkInputArgs.push_back(Args.MakeArgString(OptValue));
      } else if (Name.equals_insensitive("WHOLEARCHIVE") && HasValue) {
        LinkInputArgs.push_back("--whole-archive");
        LinkInputArgs.push_back(Args.MakeArgString(OptValue));
        LinkInputArgs.push_back("--no-whole-archive");
      } else if (Name.equals_insensitive("VERBOSE")) {
        LinkOverrideArgs.push_back("--verbose");
      } else if (Name.equals_insensitive("DEBUG") ||
                 Name.equals_insensitive("OPT") ||
                 Name.equals_insensitive("INCREMENTAL") ||
                 Name.equals_insensitive("MANIFEST") ||
                 Name.equals_insensitive("MANIFESTFILE") ||
                 Name.equals_insensitive("PDB") ||
                 Name.equals_insensitive("SAFESEH") ||
                 Name.equals_insensitive("NXCOMPAT") ||
                 Name.equals_insensitive("DYNAMICBASE") ||
                 Name.equals_insensitive("LARGEADDRESSAWARE") ||
                 Name.equals_insensitive("GUARD") ||
                 Name.equals_insensitive("LTCG") ||
                 Name.equals_insensitive("RELEASE") ||
                 Name.equals_insensitive("MAP") ||
                 Name.equals_insensitive("PROFILE") ||
                 Name.equals_insensitive("FIXED") ||
                 Name.equals_insensitive("FORCE") ||
                 Name.equals_insensitive("VERSION") ||
                 Name.equals_insensitive("TSAWARE") ||
                 Name.equals_insensitive("NOLOGO")) {
        // Claimed and ignored; see the comment above.
      } else if (S.ends_with_insensitive(".lib") ||
                 S.ends_with_insensitive(".obj") ||
                 S.ends_with_insensitive(".def") ||
                 S.ends_with_insensitive(".a")) {
        // Absolute POSIX path to an input file, not an option.
        LinkInputArgs.push_back(Args.MakeArgString(S));
      } else {
        Unsupported();
      }
    }
    Args.ClaimAllArgs(options::OPT__SLASH_link);
  }
  const bool NoDefaultLibs =
      Args.hasArg(options::OPT_nodefaultlibs) || LinkNoDefaultLibs;
  const bool Shared =
      Args.hasArg(options::OPT_shared) ||
      (IsCLWinCE && (Args.hasArg(options::OPT__SLASH_LD,
                                 options::OPT__SLASH_LDd) ||
                     LinkShared));

  if (Shared) {
    if (IsWinCE) {
      // No leading underscore on ARM WinCE (mainCRTStartup has none
      // either).  Provided by wince-sysroot/crt/crt0_dll.c in
      // libwince-crt.a (design/dll.md): PROCESS_ATTACH runs libc
      // init + .CRT$XI/XC initialisers + weak user DllMain,
      // PROCESS_DETACH mirrors it.  The default library line below
      // is shared with the exe path, so a -shared link gets the
      // same crt/libc/libc++/libunwind/builtins/import libraries;
      // exports come from __declspec(dllexport) and/or a .def input,
      // and --out-implib is added below for -shared.
      EntryPoint.append("DllMainCRTStartup");
    } else {
      switch (T.getArch()) {
      default:
        llvm_unreachable("unsupported architecture");
      case llvm::Triple::aarch64:
      case llvm::Triple::arm:
      case llvm::Triple::thumb:
      case llvm::Triple::x86_64:
        EntryPoint.append("_DllMainCRTStartup");
        break;
      case llvm::Triple::x86:
        EntryPoint.append("_DllMainCRTStartup@12");
        break;
      }
    }

    CmdArgs.push_back("-shared");
    // WinCE links statically by default (single self-contained exe;
    // coredll/ws2 are the only DLLs, via import libraries).
    CmdArgs.push_back(IsWinCE || Args.hasArg(options::OPT_static)
                          ? "-Bstatic"
                          : "-Bdynamic");

    CmdArgs.push_back("--enable-auto-image-base");

    if (!IsWinCE || (!NoStdLib && !NoStartFiles)) {
      CmdArgs.push_back("--entry");
      CmdArgs.push_back(Args.MakeArgString(EntryPoint));
    }
  } else {
    if (IsWinCE) {
      // -mwindows selects the WinMain entry, -mconsole (and the
      // default) the main entry.  The subsystem is windowsce
      // either way; WinCE has no console subsystem.  The last of
      // the two options wins, as in the MinGW driver.
      Args.ClaimAllArgs(options::OPT_mwindows);
      Args.ClaimAllArgs(options::OPT_mconsole);
      // CeGCC compatibility: -mwin32 (define WIN32, drop the Unix
      // surface) and -mthreads (select the threaded crt) are
      // already the only behaviour on WinCE -- there is no Unix
      // surface to drop and pthread is merged into libc -- so
      // both are accepted and claimed here and in
      // addClangTargetOptions.  -mwin32 additionally defines
      // WIN32 at compile time (Clang.cpp).
      Args.ClaimAllArgs(options::OPT_mwin32);
      Args.ClaimAllArgs(options::OPT_mthreads);
      const llvm::opt::Arg *EntryArg =
          Args.getLastArg(options::OPT_mwindows, options::OPT_mconsole);
      EntryPoint.append(EntryArg && EntryArg->getOption().matches(
                                        options::OPT_mwindows)
                            ? "WinMainCRTStartup"
                            : "mainCRTStartup");
    } else {
      EntryPoint.append("mainCRTStartup");
    }

    CmdArgs.push_back(IsWinCE || Args.hasArg(options::OPT_static)
                          ? "-Bstatic"
                          : "-Bdynamic");

    if (!NoStdLib && !NoStartFiles) {
      CmdArgs.push_back("--entry");
      CmdArgs.push_back(Args.MakeArgString(EntryPoint));
    }

    // FIXME: handle subsystem
  }

  if (T.isOSWinCE()) {
    // Default to the Windows CE subsystem; a user -Wl,--subsystem
    // later on the command line overrides this (LLD takes the last).
    CmdArgs.push_back("--subsystem");
    CmdArgs.push_back("windowsce:6.0");
    // No --thumb-entry here, even for -mthumb: the entry mode is
    // a property of the entry symbol, not of this link's codegen
    // flag.  A Thumb mainCRTStartup carries the LSB in its symbol
    // value (WinCOFFObjectWriter, WinCE only) and LLD propagates
    // it to AddressOfEntryPoint; an ARM mainCRTStartup linked
    // with -mthumb user code (mixed build against the ARM sysroot
    // archives) must keep an even entry, which forcing
    // --thumb-entry would break by sending the loader into ARM
    // code in Thumb mode.  --thumb-entry remains available as
    // -Wl,--thumb-entry for entry objects that record no mode
    // (hand assembly without .thumb_func).
  }

  // NOTE: deal with multiple definitions on Windows (e.g. COMDAT)
  CmdArgs.push_back("--allow-multiple-definition");

  CmdArgs.push_back("-o");
  CmdArgs.push_back(Output.getFilename());

  if (Shared || Args.hasArg(options::OPT_rdynamic)) {
    SmallString<261> ImpLib(Output.getFilename());
    llvm::sys::path::replace_extension(ImpLib, ".lib");

    CmdArgs.push_back("--out-implib");
    CmdArgs.push_back(Args.MakeArgString(ImpLib));
  }

  Args.AddAllArgs(CmdArgs, options::OPT_L);
  // /link /LIBPATH: directories are user library paths, so they
  // come before the sysroot directories below.
  CmdArgs.append(LinkLibPathArgs.begin(), LinkLibPathArgs.end());
  TC.AddFilePathLibArgs(Args, CmdArgs);
  if (IsWinCE) {
    // Sysroot library directories after the user's -L paths (user
    // paths win for -l searches) and before the inputs, so a user
    // -lm/-lpthread/-lcoredll resolves against the sysroot.  The
    // default libraries below are named by full path, not -l, so
    // they cannot be shadowed and a missing sysroot is reported
    // with the exact path that was expected.
    CmdArgs.push_back(Args.MakeArgString("-L" + TC.getWinCELibDir()));
    CmdArgs.push_back(
        Args.MakeArgString("-L" + TC.getWinCEDeviceLibDir()));
  }
  // /link overrides (/OUT, /ENTRY, /SUBSYSTEM, /IMPLIB, ...)
  // come after the defaults above so the last occurrence wins
  // in lld, and /link input files/libraries come after the
  // compilation inputs but before the default runtime line.
  CmdArgs.append(LinkOverrideArgs.begin(), LinkOverrideArgs.end());
  AddLinkerInputs(TC, Inputs, Args, CmdArgs, JA);
  CmdArgs.append(LinkInputArgs.begin(), LinkInputArgs.end());

  if (IsWinCE) {
    if (!NoStdLib && !NoDefaultLibs) {
      // Default WinCE link line.  This is the order the hand-written
      // wince-smoke/build-*.sh scripts proved on device (QEMU):
      // crt and libc reference each other (crt argv uses malloc,
      // libc file layer uses crt UTF conversion), libc++ references
      // libc++abi/libc, libc++abi references libunwind/libc, and
      // builtins (emutls/atomics) reference libc.  The repeated
      // crt/libc pair closes the cycle for single-pass linkers;
      // LLD does not need it but it is harmless there.
      //
      // libm.a is linked by full path like libc.a: LLVM libc
      // ships math as a separate archive (design/libc-migration.md
      // section 9), and a program using sqrt() must link with no
      // hand-written -lm.  In a libc-min sysroot libm.a is an
      // empty stub (math is merged into libc.a), so this is
      // harmless there.  It appears after each libc.a because
      // libm references libc (errno) and libc++ references libm.
      //
      // libunwind is linked for C programs too: EHABI .exidx
      // entries reference __aeabi_unwind_cpp_pr0/1/2 from it.
      // libc++/libc++abi are C++-only.  The Microsoft C++ ABI
      // flavour links its own Microsoft-ABI libc++.a plus
      // libwince-msvc-rt.a (type_info/RTTI, exceptions over
      // EHABI, terminate/new registries) instead of
      // libc++abi.a, whose Itanium contract (__cxa_*,
      // __gxx_personality_v0) cannot serve Microsoft-mangled
      // code.  coredll/ws2 import
      // libraries come from the device subtree (ordinal imports
      // are device data); ws2 is linked unconditionally because
      // libc's socket object is only pulled from the archive when
      // the program references a socket function, and an import
      // library with no referenced symbols adds no imports to the
      // output.
      // clang-cl is not clang++ (CCCIsCXX is false), so
      // ShouldLinkCXXStdlib alone would drop libc++ and the
      // MSVC-ABI runtime from a clang-cl C++ link.  Desktop
      // clang-cl gets them from header auto-link
      // (#pragma comment(lib, ...)); our libc++ auto-link is
      // suppressed on WinCE, and by link time the inputs are
      // object files whose source language is no longer
      // visible.  MSVC's cl always links the C++ runtime, so
      // CL mode does too: both archives are static, so a pure
      // C program pulls no members from them.
      bool LinkCXXStdlib = TC.ShouldLinkCXXStdlib(Args) ||
                           (IsCLWinCE &&
                            !Args.hasArg(options::OPT_nostdlibxx));
      if (LinkCXXStdlib &&
          TC.GetCXXStdlibType(Args) != ToolChain::CST_Libcxx) {
        const llvm::opt::Arg *A =
            Args.getLastArg(options::OPT_stdlib_EQ);
        D.Diag(diag::err_drv_unsupported_stdlib_for_platform)
            << (A ? A->getValue() : "libstdc++") << "WinCE";
      }
      if (TC.GetRuntimeLibType(Args) == ToolChain::RLT_Libgcc) {
        const llvm::opt::Arg *A = Args.getLastArg(options::OPT_rtlib_EQ);
        D.Diag(diag::err_drv_unsupported_rtlib_for_platform)
            << (A ? A->getValue() : "libgcc") << "WinCE";
      }
      const std::string LibDir = TC.getWinCELibDir();
      const std::string DeviceLibDir = TC.getWinCEDeviceLibDir();
      auto AddSysrootLib = [&](llvm::StringRef Dir, llvm::StringRef Name) {
        SmallString<128> Path(Dir);
        llvm::sys::path::append(Path, Name);
        CmdArgs.push_back(Args.MakeArgString(Path));
      };
      if (!NoStartFiles)
        AddSysrootLib(LibDir, "libwince-crt.a");
      AddSysrootLib(LibDir, "libc.a");
      AddSysrootLib(LibDir, "libm.a");
      if (LinkCXXStdlib) {
        if (T.isWinCEMSVCEnvironment()) {
          AddSysrootLib(LibDir, "libc++.a");
          AddSysrootLib(LibDir, "libwince-msvc-rt.a");
        } else {
          AddSysrootLib(LibDir, "libc++.a");
          AddSysrootLib(LibDir, "libc++abi.a");
        }
      }
      AddSysrootLib(LibDir, "libunwind.a");
      if (!NoStartFiles)
        AddSysrootLib(LibDir, "libwince-crt.a");
      AddSysrootLib(LibDir, "libc.a");
      AddSysrootLib(LibDir, "libm.a");
      AddSysrootLib(LibDir, "libclang_rt.builtins.a");
      AddSysrootLib(DeviceLibDir, "coredll.lib");
      AddSysrootLib(DeviceLibDir, "ws2.lib");
      if (Args.hasArg(options::OPT_fexperimental_library) &&
          LinkCXXStdlib &&
          !T.isWinCEMSVCEnvironment())
        CmdArgs.push_back("-lc++experimental");
    }
  } else {
    if (TC.ShouldLinkCXXStdlib(Args)) {
      bool StaticCXX = Args.hasArg(options::OPT_static_libstdcxx) &&
                       !Args.hasArg(options::OPT_static);
      if (StaticCXX)
        CmdArgs.push_back("-Bstatic");
      TC.AddCXXStdlibLibArgs(Args, CmdArgs);
      if (StaticCXX)
        CmdArgs.push_back("-Bdynamic");
    }

    if (!NoStdLib && !NoDefaultLibs) {
      // TODO handle /MT[d] /MD[d]
      CmdArgs.push_back("-lmsvcrt");
      AddRunTimeLibs(TC, D, CmdArgs, Args);
    }
  }

  if (TC.getSanitizerArgs(Args).needsAsanRt()) {
    // TODO handle /MT[d] /MD[d]
    if (Args.hasArg(options::OPT_shared)) {
      CmdArgs.push_back(TC.getCompilerRTArgString(Args, "asan_dll_thunk"));
    } else {
      for (const auto &Lib : {"asan_dynamic", "asan_dynamic_runtime_thunk"})
        CmdArgs.push_back(TC.getCompilerRTArgString(Args, Lib));
      // Make sure the dynamic runtime thunk is not optimized out at link time
      // to ensure proper SEH handling.
      CmdArgs.push_back(Args.MakeArgString("--undefined"));
      CmdArgs.push_back(Args.MakeArgString(TC.getArch() == llvm::Triple::x86
                                               ? "___asan_seh_interceptor"
                                               : "__asan_seh_interceptor"));
    }
  }

  Exec = Args.MakeArgString(TC.GetLinkerPath());

  C.addCommand(std::make_unique<Command>(JA, *this,
                                         ResponseFileSupport::AtFileUTF8(),
                                         Exec, CmdArgs, Inputs, Output));
}

CrossWindowsToolChain::CrossWindowsToolChain(const Driver &D,
                                             const llvm::Triple &T,
                                             const llvm::opt::ArgList &Args)
    : Generic_GCC(D, T, Args) {}

ToolChain::UnwindTableLevel
CrossWindowsToolChain::getDefaultUnwindTableLevel(const ArgList &Args) const {
  // WinCE uses ARM EHABI (.exidx/.extab). Synchronous unwind tables by
  // default so that C++ exceptions can pass through C frames (and C
  // frames get a real exidx entry instead of .cantunwind). Asynchronous
  // tables would also cover prologue PCs, at a size cost; there is no
  // signal-based unwinding to serve, so start synchronous. Note the
  // driver still suppresses the default under -ffreestanding, so
  // runtimes must pass -funwind-tables explicitly.
  if (getTriple().isOSWinCE())
    return UnwindTableLevel::Synchronous;
  // FIXME: all non-x86 targets need unwind tables, however, LLVM currently does
  // not know how to emit them.
  return getArch() == llvm::Triple::x86_64 ? UnwindTableLevel::Asynchronous : UnwindTableLevel::None;
}

bool CrossWindowsToolChain::isPICDefault() const {
  return getArch() == llvm::Triple::x86_64;
}

bool CrossWindowsToolChain::isPIEDefault(const llvm::opt::ArgList &Args) const {
  return getArch() == llvm::Triple::x86_64;
}

bool CrossWindowsToolChain::isPICDefaultForced() const {
  return getArch() == llvm::Triple::x86_64;
}

std::string CrossWindowsToolChain::getWinCESysRoot() const {
  const Driver &D = getDriver();
  if (!D.SysRoot.empty())
    return D.SysRoot;
  // Installed layout: the sysroot sits next to the toolchain prefix,
  // named by triple (<prefix>/bin/clang, <prefix>/<triple>/include).
  // It is named unconditionally, even if it does not exist yet, so
  // that diagnostics show where the sysroot is expected; a missing
  // -isystem directory is not warned about, and a missing default
  // library is reported by the linker with its full path.
  SmallString<128> Path(D.Dir);
  llvm::sys::path::append(Path, "..", getTriple().str());
  llvm::sys::path::remove_dots(Path, /*remove_dot_dot=*/true);
  return std::string(Path);
}

std::string CrossWindowsToolChain::getWinCELibDir() const {
  SmallString<128> Path(getWinCESysRoot());
  // The library directory is named after the full triple, so
  // the Microsoft C++ ABI flavour (armv5te-unknown-wince-msvc)
  // has its own root-separated sysroot: its libc++ is built
  // for the Microsoft ABI and its include/c++/v1/__config_site
  // differs from the Itanium flavour's, so the two cannot
  // share a root (design/msvc-libcxx-sysroot.md section 3.2).
  // The C archives are identical and are packaged into both
  // roots; pointing --sysroot at the wrong flavour's root
  // fails loudly with the missing full path instead of
  // silently linking the wrong-ABI libc++.
  llvm::sys::path::append(Path, "lib", getTriple().str());
  return std::string(Path);
}

std::string CrossWindowsToolChain::getWinCEDeviceLibDir() const {
  SmallString<128> Path(getWinCESysRoot());
  llvm::sys::path::append(Path, "device", "lib");
  return std::string(Path);
}

ToolChain::CXXStdlibType
CrossWindowsToolChain::GetDefaultCXXStdlibType() const {
  if (getTriple().isOSWinCE())
    return ToolChain::CST_Libcxx;
  return ToolChain::GetDefaultCXXStdlibType();
}

ToolChain::CXXStdlibType CrossWindowsToolChain::GetCXXStdlibType(
    const llvm::opt::ArgList &Args) const {
  // The base implementation honours the host clang's configured
  // default (which may be libstdc++); WinCE only has libc++, so
  // only an explicit -stdlib= may select anything else (and the
  // linker then diagnoses it).
  if (getTriple().isOSWinCE() && !Args.hasArg(options::OPT_stdlib_EQ))
    return ToolChain::CST_Libcxx;
  return ToolChain::GetCXXStdlibType(Args);
}

ToolChain::RuntimeLibType
CrossWindowsToolChain::GetDefaultRuntimeLibType() const {
  if (getTriple().isOSWinCE())
    return ToolChain::RLT_CompilerRT;
  return ToolChain::GetDefaultRuntimeLibType();
}

ToolChain::RuntimeLibType CrossWindowsToolChain::GetRuntimeLibType(
    const llvm::opt::ArgList &Args) const {
  if (getTriple().isOSWinCE() && !Args.hasArg(options::OPT_rtlib_EQ))
    return ToolChain::RLT_CompilerRT;
  return ToolChain::GetRuntimeLibType(Args);
}

void CrossWindowsToolChain::addClangTargetOptions(
    const llvm::opt::ArgList &DriverArgs, llvm::opt::ArgStringList &CC1Args,
    BoundArch BA, Action::OffloadKind DeviceOffloadKind) const {
  if (getTriple().isOSWinCE()) {
    // -mwindows/-mconsole select the crt entry point at link time;
    // they have no cc1 effect and must not warn as unused when
    // compiling.
    for (auto Opt : {options::OPT_mwindows, options::OPT_mconsole,
                      options::OPT_mwin32, options::OPT_mthreads})
      if (llvm::opt::Arg *A = DriverArgs.getLastArgNoClaim(Opt))
        A->ignoreTargetSpecific();
  }
  ToolChain::addClangTargetOptions(DriverArgs, CC1Args, BA,
                                     DeviceOffloadKind);
}

void CrossWindowsToolChain::
AddClangSystemIncludeArgs(const llvm::opt::ArgList &DriverArgs,
                          llvm::opt::ArgStringList &CC1Args) const {
  const Driver &D = getDriver();
  const std::string &SysRoot = D.SysRoot;

  auto AddSystemAfterIncludes = [&]() {
    for (const auto &P : DriverArgs.getAllArgValues(options::OPT_isystem_after))
      addSystemInclude(DriverArgs, CC1Args, P);
  };

  if (DriverArgs.hasArg(options::OPT_nostdinc)) {
    AddSystemAfterIncludes();
    return;
  }

  if (getTriple().isOSWinCE()) {
    // WinCE sysroot layout (see getWinCESysRoot): libc headers in
    // include/, generated device SDK headers in device/include/.
    // The device headers come last so the libc headers win any
    // name collision, and so a sysroot without the device subtree
    // (the public package) still compiles plain C/C++.
    if (!DriverArgs.hasArg(options::OPT_nobuiltininc)) {
      SmallString<128> ResourceDir(D.ResourceDir);
      llvm::sys::path::append(ResourceDir, "include");
      addSystemInclude(DriverArgs, CC1Args, ResourceDir);
    }
    AddSystemAfterIncludes();
    if (!DriverArgs.hasArg(options::OPT_nostdlibinc)) {
      const std::string WinCESysRoot = getWinCESysRoot();
      addExternCSystemInclude(DriverArgs, CC1Args,
                              WinCESysRoot + "/include");
      addExternCSystemInclude(DriverArgs, CC1Args,
                              WinCESysRoot + "/device/include");
    }
    return;
  }

  if (!DriverArgs.hasArg(options::OPT_nostdlibinc))
    addSystemInclude(DriverArgs, CC1Args, SysRoot + "/usr/local/include");
  if (!DriverArgs.hasArg(options::OPT_nobuiltininc)) {
    SmallString<128> ResourceDir(D.ResourceDir);
    llvm::sys::path::append(ResourceDir, "include");
    addSystemInclude(DriverArgs, CC1Args, ResourceDir);
  }
  AddSystemAfterIncludes();
  if (!DriverArgs.hasArg(options::OPT_nostdlibinc))
    addExternCSystemInclude(DriverArgs, CC1Args, SysRoot + "/usr/include");
}

void CrossWindowsToolChain::
AddClangCXXStdlibIncludeArgs(const llvm::opt::ArgList &DriverArgs,
                             llvm::opt::ArgStringList &CC1Args) const {
  if (DriverArgs.hasArg(options::OPT_nostdinc) ||
      DriverArgs.hasArg(options::OPT_nostdincxx))
    return;

  if (getTriple().isOSWinCE()) {
    if (DriverArgs.hasArg(options::OPT_nostdlibinc))
      return;
    if (GetCXXStdlibType(DriverArgs) == ToolChain::CST_Libcxx)
      addSystemInclude(DriverArgs, CC1Args,
                       getWinCESysRoot() + "/include/c++/v1");
    return;
  }

  const std::string &SysRoot = getDriver().SysRoot;
  if (GetCXXStdlibType(DriverArgs) == ToolChain::CST_Libcxx)
    addSystemInclude(DriverArgs, CC1Args, SysRoot + "/usr/include/c++/v1");
}

void CrossWindowsToolChain::
AddCXXStdlibLibArgs(const llvm::opt::ArgList &Args,
                    llvm::opt::ArgStringList &CmdArgs) const {
  // WinCE: libc++ is added by the linker's default-library
  // sequence (with libc++abi/libunwind, in the proven order), not
  // here.  This function is only called from that linker for this
  // toolchain, so adding -lc++ here as well would duplicate it.
  if (getTriple().isOSWinCE())
    return;
  if (GetCXXStdlibType(Args) == ToolChain::CST_Libcxx) {
    CmdArgs.push_back("-lc++");
    if (Args.hasArg(options::OPT_fexperimental_library))
      CmdArgs.push_back("-lc++experimental");
  }
}

clang::SanitizerMask CrossWindowsToolChain::getSupportedSanitizers(
    BoundArch BA, Action::OffloadKind DeviceOffloadKind) const {
  SanitizerMask Res = ToolChain::getSupportedSanitizers(BA, DeviceOffloadKind);
  Res |= SanitizerKind::Address;
  Res |= SanitizerKind::PointerCompare;
  Res |= SanitizerKind::PointerSubtract;
  return Res;
}

Tool *CrossWindowsToolChain::buildLinker() const {
  return new tools::CrossWindows::Linker(*this);
}

Tool *CrossWindowsToolChain::buildAssembler() const {
  return new tools::CrossWindows::Assembler(*this);
}

llvm::ExceptionHandling CrossWindowsToolChain::GetExceptionModel(
    const llvm::opt::ArgList &Args) const {
  // Windows CE uses table-based ARM EHABI (.ARM.exidx/.ARM.extab) from the
  // start; SJLJ is deliberately not used. Desktop Windows ARM keeps its
  // existing default.
  if (getTriple().isOSWinCE())
    return llvm::ExceptionHandling::ARM;
  return ToolChain::GetExceptionModel(Args);
}
