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
  const bool NoDefaultLibs = Args.hasArg(options::OPT_nodefaultlibs);

  if (Args.hasArg(options::OPT_shared)) {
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

  if (Args.hasArg(options::OPT_shared) || Args.hasArg(options::OPT_rdynamic)) {
    SmallString<261> ImpLib(Output.getFilename());
    llvm::sys::path::replace_extension(ImpLib, ".lib");

    CmdArgs.push_back("--out-implib");
    CmdArgs.push_back(Args.MakeArgString(ImpLib));
  }

  Args.AddAllArgs(CmdArgs, options::OPT_L);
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
  AddLinkerInputs(TC, Inputs, Args, CmdArgs, JA);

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
      // libc++/libc++abi are C++-only.  coredll/ws2 import
      // libraries come from the device subtree (ordinal imports
      // are device data); ws2 is linked unconditionally because
      // libc's socket object is only pulled from the archive when
      // the program references a socket function, and an import
      // library with no referenced symbols adds no imports to the
      // output.
      if (TC.ShouldLinkCXXStdlib(Args) &&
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
      if (TC.ShouldLinkCXXStdlib(Args)) {
        AddSysrootLib(LibDir, "libc++.a");
        AddSysrootLib(LibDir, "libc++abi.a");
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
          TC.ShouldLinkCXXStdlib(Args))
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
    for (auto Opt : {options::OPT_mwindows, options::OPT_mconsole})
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
