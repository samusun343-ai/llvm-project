//===-- ARMWinCOFFStreamer.cpp - ARM Target WinCOFF Streamer ----*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "ARMMCTargetDesc.h"
#include "ARMUnwindOpAsm.h"
#include "MCTargetDesc/ARMMCAsmInfo.h"
#include "llvm/ADT/Twine.h"
#include "llvm/BinaryFormat/COFF.h"
#include "llvm/MC/MCAsmBackend.h"
#include "llvm/MC/MCAsmInfo.h"
#include "llvm/MC/MCAssembler.h"
#include "llvm/MC/MCCodeEmitter.h"
#include "llvm/MC/MCContext.h"
#include "llvm/MC/MCExpr.h"
#include "llvm/MC/MCFixup.h"
#include "llvm/MC/MCObjectWriter.h"
#include "llvm/MC/MCRegisterInfo.h"
#include "llvm/MC/MCSectionCOFF.h"
#include "llvm/MC/MCWin64EH.h"
#include "llvm/MC/MCWinCOFFStreamer.h"
#include "llvm/Support/ARMEHABI.h"
#include "llvm/Support/Alignment.h"
#include <cassert>
#include <utility>

using namespace llvm;

namespace {
// ARM EHABI (.exidx/.extab) generation for WinCE, which is COFF but
// does not use WinEH. The state machine below intentionally mirrors
// the one in ARMELFStreamer.cpp (emitFnStart/emitFnEnd/
// FlushUnwindOpcodes/...): the unwind-opcode encoding itself is
// shared (ARMUnwindOpAsm), but the section/relocation plumbing is
// format-specific, and extracting a common helper would put the ELF
// path at regression risk for no functional gain yet. Duplication
// is deliberate; revisit once both sides have tests.
//
// Differences from the ELF version:
//  * Sections are named ".exidx"/".extab" (PE section names are 8
//    bytes; ".ARM.exidx" would be truncated by the linker).
//  * For a COMDAT function the exidx/extab sections are associative
//    COMDAT sections keyed on the function's COMDAT symbol, so they
//    follow template/inline deduplication and linker GC of the
//    function. Non-COMDAT functions append to the plain sections
//    (non-COMDAT chunks are never GC'd, so no dangling entry can
//    outlive its function).
//  * prel31 references use the private IMAGE_REL_ARM_PREL31
//    relocation and the personality keep-alive uses
//    IMAGE_REL_ARM_ABSOLUTE (see COFF.h / ARMWinCOFFObjectWriter).
// The callbacks are only driven when ExceptionsType is ARM (WinCE);
// desktop Windows ARM keeps using the WinEH path below.
class ARMWinCOFFStreamer : public MCWinCOFFStreamer {
  Win64EH::ARMUnwindEmitter EHStreamer;

public:
  ARMWinCOFFStreamer(MCContext &C, std::unique_ptr<MCAsmBackend> AB,
                     std::unique_ptr<MCCodeEmitter> CE,
                     std::unique_ptr<MCObjectWriter> OW)
      : MCWinCOFFStreamer(C, std::move(AB), std::move(CE), std::move(OW)) {
    EHReset();
  }

  void emitWinEHHandlerData(SMLoc Loc) override;
  void emitWindowsUnwindTables() override;
  void emitWindowsUnwindTables(WinEH::FrameInfo *Frame) override;

  void finishImpl() override;

  void reset() override {
    EHReset();
    IsThumb = false;
    MCWinCOFFStreamer::reset();
  }

  // ARM EHABI directives (WinCE).
  bool isEHABI() const {
    return getContext().getAsmInfo().getExceptionHandlingType() ==
           ExceptionHandling::ARM;
  }
  void emitFnStart();
  void emitFnEnd();
  void emitCantUnwind();
  void emitPersonality(const MCSymbol *Per);
  void emitPersonalityIndex(unsigned Index);
  void emitHandlerData();
  void emitSetFP(MCRegister NewFPReg, MCRegister NewSPReg,
                 int64_t Offset = 0);
  void emitMovSP(MCRegister Reg, int64_t Offset = 0);
  void emitPad(int64_t Offset);
  void emitRegSave(const SmallVectorImpl<MCRegister> &RegList, bool IsVector);
  void emitUnwindRaw(int64_t Offset,
                     const SmallVectorImpl<uint8_t> &Opcodes);

  // Current code mode, tracked from .code 16/.code 32 (the asm
  // printer emits one at every function entry label) and
  // .thumb_func.  Only used to propagate Thumb mode to the EHABI
  // FnStart label below; desktop Windows is Thumb-only and its
  // WinEH path never reads this.
  void setIsThumb(bool Val) { IsThumb = Val; }

private:
  void EHReset();
  void EmitPersonalityFixup(StringRef Name);
  void FlushPendingOffset();
  void FlushUnwindOpcodes(bool NoHandlerData);
  MCSectionCOFF *getEHSection(StringRef Name, const MCSymbol &Fn);
  void SwitchToExTabSection(const MCSymbol &FnStart);
  void SwitchToExIdxSection(const MCSymbol &FnStart);

  // ARM exception handling frame information.
  MCSymbol *ExTab;
  MCSymbol *FnStart;
  const MCSymbol *Personality;
  unsigned PersonalityIndex;
  MCRegister FPReg;      // Frame pointer register.
  int64_t FPOffset;      // Offset: (final frame pointer) - (initial $sp).
  int64_t SPOffset;      // Offset: (final $sp) - (initial $sp).
  int64_t PendingOffset; // Offset: (final $sp) - (emitted $sp).
  bool UsedFP;
  bool CantUnwind;
  bool IsThumb = false;
  SmallVector<uint8_t, 64> Opcodes;
  UnwindOpcodeAssembler UnwindOpAsm;
};

void ARMWinCOFFStreamer::emitWinEHHandlerData(SMLoc Loc) {
  MCStreamer::emitWinEHHandlerData(Loc);

  // We have to emit the unwind info now, because this directive
  // actually switches to the .xdata section!
  EHStreamer.EmitUnwindInfo(*this, getCurrentWinFrameInfo(),
                            /* HandlerData = */ true);
}

void ARMWinCOFFStreamer::emitWindowsUnwindTables(WinEH::FrameInfo *Frame) {
  EHStreamer.EmitUnwindInfo(*this, Frame, /* HandlerData = */ false);
}

void ARMWinCOFFStreamer::emitWindowsUnwindTables() {
  if (!getNumWinFrameInfos())
    return;
  EHStreamer.Emit(*this);
}

void ARMWinCOFFStreamer::finishImpl() {
  emitFrames();
  emitWindowsUnwindTables();

  MCWinCOFFStreamer::finishImpl();
}

static std::string getAEABIUnwindPersonalityName(unsigned Index) {
  assert(Index < ARM::EHABI::NUM_PERSONALITY_INDEX &&
         "Invalid personality index");
  return (Twine("__aeabi_unwind_cpp_pr") + Twine(Index)).str();
}

MCSectionCOFF *ARMWinCOFFStreamer::getEHSection(StringRef Name,
                                                const MCSymbol &Fn) {
  MCContext &Ctx = getContext();
  MCSectionCOFF *Base = Ctx.getCOFFSection(
      Name, COFF::IMAGE_SCN_CNT_INITIALIZED_DATA | COFF::IMAGE_SCN_MEM_READ);
  const auto &FnSection = static_cast<const MCSectionCOFF &>(Fn.getSection());
  if (MCSymbol *KeySym = FnSection.getCOMDATSymbol())
    return Ctx.getAssociativeCOFFSection(Base, KeySym);
  return Base;
}

void ARMWinCOFFStreamer::SwitchToExTabSection(const MCSymbol &FnStart) {
  switchSection(getEHSection(".extab", FnStart));
  emitValueToAlignment(Align(4), 0, 1, 0);
}

void ARMWinCOFFStreamer::SwitchToExIdxSection(const MCSymbol &FnStart) {
  switchSection(getEHSection(".exidx", FnStart));
  emitValueToAlignment(Align(4), 0, 1, 0);
}

void ARMWinCOFFStreamer::EHReset() {
  ExTab = nullptr;
  FnStart = nullptr;
  Personality = nullptr;
  PersonalityIndex = ARM::EHABI::NUM_PERSONALITY_INDEX;
  FPReg = ARM::SP;
  FPOffset = 0;
  SPOffset = 0;
  PendingOffset = 0;
  UsedFP = false;
  CantUnwind = false;

  Opcodes.clear();
  UnwindOpAsm.Reset();
}

void ARMWinCOFFStreamer::emitFnStart() {
  assert(FnStart == nullptr);
  FnStart = getContext().createTempSymbol();
  // Propagate Thumb mode to the FnStart label so the .exidx entry's
  // prel31 decodes to an odd function address for a Thumb function.
  // The personality derives the landing pad address from the region
  // start (this address) plus an offset, so an even FnStart would
  // resume a Thumb landing pad in ARM mode.  FnStart is a temporary
  // symbol, so the COFF writer puts the LSB in the PREL31 addend
  // (WinCOFFObjectWriter::recordRelocation); the linker's exidx
  // sort decodes/re-encodes prel31 and preserves the odd value,
  // and libunwind strips the LSB when searching.  This mirrors
  // ELF, where the function symbol value itself is odd.
  if (IsThumb)
    getAssembler().setIsThumbFunc(FnStart);
  emitLabel(FnStart);
}

void ARMWinCOFFStreamer::emitFnEnd() {
  assert(FnStart && ".fnstart must precede .fnend");

  // Emit unwind opcodes if there is no .handlerdata directive.
  if (!ExTab && !CantUnwind)
    FlushUnwindOpcodes(true);

  // Emit the exception index table entry.
  SwitchToExIdxSection(*FnStart);

  // Keep the compact-model personality routine alive through linker
  // GC with a no-op (IMAGE_REL_ARM_ABSOLUTE) reference at the entry,
  // the COFF equivalent of the ELF R_ARM_NONE fixup. Unlike ELF
  // there is no Android-style exemption to make here.
  if (PersonalityIndex < ARM::EHABI::NUM_PERSONALITY_INDEX)
    EmitPersonalityFixup(getAEABIUnwindPersonalityName(PersonalityIndex));

  const MCSymbolRefExpr *FnStartRef =
      MCSymbolRefExpr::create(FnStart, ARM::S_PREL31, getContext());
  emitValue(FnStartRef, 4);

  if (CantUnwind) {
    emitInt32(ARM::EHABI::EXIDX_CANTUNWIND);
  } else if (ExTab) {
    // Emit a reference to the unwind opcodes in the ".extab" section.
    const MCSymbolRefExpr *ExTabEntryRef =
        MCSymbolRefExpr::create(ExTab, ARM::S_PREL31, getContext());
    emitValue(ExTabEntryRef, 4);
  } else {
    // For __aeabi_unwind_cpp_pr0 the unwind opcodes are inlined in
    // the second word of the exception index table entry.
    assert(PersonalityIndex == ARM::EHABI::AEABI_UNWIND_CPP_PR0 &&
           "Compact model must use __aeabi_unwind_cpp_pr0 as personality");
    assert(Opcodes.size() == 4u &&
           "Unwind opcode size for __aeabi_unwind_cpp_pr0 must be equal to 4");
    uint64_t Intval = Opcodes[0] | Opcodes[1] << 8 | Opcodes[2] << 16 |
                      Opcodes[3] << 24;
    emitIntValue(Intval, Opcodes.size());
  }

  // Switch back to the section containing FnStart.
  switchSection(&FnStart->getSection());

  EHReset();
}

void ARMWinCOFFStreamer::emitCantUnwind() { CantUnwind = true; }

// Add the keep-alive fixup at the current position.
void ARMWinCOFFStreamer::EmitPersonalityFixup(StringRef Name) {
  const MCSymbol *PersonalitySym = getContext().getOrCreateSymbol(Name);
  visitUsedSymbol(*PersonalitySym);

  const MCSymbolRefExpr *PersonalityRef =
      MCSymbolRefExpr::create(PersonalitySym, ARM::S_ARM_NONE, getContext());
  addFixup(PersonalityRef, FK_Data_4);
}

void ARMWinCOFFStreamer::FlushPendingOffset() {
  if (PendingOffset != 0) {
    UnwindOpAsm.EmitSPOffset(-PendingOffset);
    PendingOffset = 0;
  }
}

void ARMWinCOFFStreamer::FlushUnwindOpcodes(bool NoHandlerData) {
  // Emit the unwind opcode to restore $sp.
  if (UsedFP) {
    const MCRegisterInfo *MRI = getContext().getRegisterInfo();
    int64_t LastRegSaveSPOffset = SPOffset - PendingOffset;
    UnwindOpAsm.EmitSPOffset(LastRegSaveSPOffset - FPOffset);
    UnwindOpAsm.EmitSetSP(MRI->getEncodingValue(FPReg));
  } else {
    FlushPendingOffset();
  }

  // Finalize the unwind opcode sequence.
  UnwindOpAsm.Finalize(PersonalityIndex, Opcodes);

  // For compact model 0 the unwind opcodes go in the .exidx entry
  // itself; no .extab entry is needed.
  if (NoHandlerData && PersonalityIndex == ARM::EHABI::AEABI_UNWIND_CPP_PR0)
    return;

  SwitchToExTabSection(*FnStart);

  assert(!ExTab);
  ExTab = getContext().createTempSymbol();
  emitLabel(ExTab);

  // Generic model: personality routine as a prel31 word. Compact
  // model (pr1/pr2) has no personality word; the index is encoded
  // in the first opcode byte.
  if (Personality) {
    const MCSymbolRefExpr *PersonalityRef = MCSymbolRefExpr::create(
        Personality, uint16_t(ARM::S_PREL31), getContext());
    emitValue(PersonalityRef, 4);
  }

  assert((Opcodes.size() % 4) == 0 &&
         "Unwind opcode size must be a multiple of 4");
  for (unsigned I = 0; I != Opcodes.size(); I += 4) {
    uint64_t Intval = Opcodes[I] | Opcodes[I + 1] << 8 |
                      Opcodes[I + 2] << 16 | Opcodes[I + 3] << 24;
    emitInt32(Intval);
  }

  // EHABI 9.2: pr1/pr2 handler data follows the unwind opcodes and
  // is terminated by zero. Without a .handlerdata directive, emit
  // the terminator ourselves. (With .handlerdata, the LSDA is
  // emitted into this section by AsmPrinter right after this.)
  if (NoHandlerData && !Personality)
    emitInt32(0);
}

void ARMWinCOFFStreamer::emitHandlerData() { FlushUnwindOpcodes(false); }

void ARMWinCOFFStreamer::emitPersonality(const MCSymbol *Per) {
  Personality = Per;
  UnwindOpAsm.setPersonality(Per);
}

void ARMWinCOFFStreamer::emitPersonalityIndex(unsigned Index) {
  assert(Index < ARM::EHABI::NUM_PERSONALITY_INDEX && "invalid index");
  PersonalityIndex = Index;
}

void ARMWinCOFFStreamer::emitSetFP(MCRegister NewFPReg, MCRegister NewSPReg,
                                   int64_t Offset) {
  assert((NewSPReg == ARM::SP || NewSPReg == FPReg) &&
         "the operand of .setfp directive should be either $sp or $fp");

  UsedFP = true;
  FPReg = NewFPReg;

  if (NewSPReg == ARM::SP)
    FPOffset = SPOffset + Offset;
  else
    FPOffset += Offset;
}

void ARMWinCOFFStreamer::emitMovSP(MCRegister Reg, int64_t Offset) {
  assert((Reg != ARM::SP && Reg != ARM::PC) &&
         "the operand of .movsp cannot be either sp or pc");
  assert(FPReg == ARM::SP && "current FP must be SP");

  FlushPendingOffset();

  FPReg = Reg;
  FPOffset = SPOffset + Offset;

  const MCRegisterInfo *MRI = getContext().getRegisterInfo();
  UnwindOpAsm.EmitSetSP(MRI->getEncodingValue(FPReg));
}

void ARMWinCOFFStreamer::emitPad(int64_t Offset) {
  SPOffset -= Offset;
  // Squash multiple .pad directives: delay the unwind opcode until
  // .save/.vsave/.handlerdata/.fnend.
  PendingOffset -= Offset;
}

static std::pair<unsigned, unsigned>
collectHWRegs(const MCRegisterInfo &MRI, unsigned Idx,
              const SmallVectorImpl<MCRegister> &RegList, bool IsVector,
              uint32_t &Mask_) {
  uint32_t Mask = 0;
  unsigned Count = 0;
  while (Idx > 0) {
    MCRegister Reg = RegList[Idx - 1];
    if (Reg == ARM::RA_AUTH_CODE)
      break;
    unsigned RegEnc = MRI.getEncodingValue(Reg);
    assert(RegEnc < (IsVector ? 32U : 16U) && "Register out of range");
    unsigned Bit = (1u << RegEnc);
    if ((Mask & Bit) == 0) {
      Mask |= Bit;
      ++Count;
    }
    --Idx;
  }

  Mask_ = Mask;
  return {Idx, Count};
}

void ARMWinCOFFStreamer::emitRegSave(
    const SmallVectorImpl<MCRegister> &RegList, bool IsVector) {
  uint32_t Mask;
  unsigned Idx, Count;
  const MCRegisterInfo &MRI = *getContext().getRegisterInfo();

  Idx = RegList.size();
  while (Idx > 0) {
    std::tie(Idx, Count) = collectHWRegs(MRI, Idx, RegList, IsVector, Mask);
    if (Count) {
      SPOffset -= Count * (IsVector ? 8 : 4);
      FlushPendingOffset();
      if (IsVector)
        UnwindOpAsm.EmitVFPRegSave(Mask);
      else
        UnwindOpAsm.EmitRegSave(Mask);
    } else if (Idx > 0 && RegList[Idx - 1] == ARM::RA_AUTH_CODE) {
      --Idx;
      SPOffset -= 4;
      FlushPendingOffset();
      UnwindOpAsm.EmitRegSave(0);
    }
  }
}

void ARMWinCOFFStreamer::emitUnwindRaw(
    int64_t Offset, const SmallVectorImpl<uint8_t> &Opcodes) {
  FlushPendingOffset();
  SPOffset = SPOffset - Offset;
  UnwindOpAsm.EmitRaw(Opcodes);
}
}

MCStreamer *
llvm::createARMWinCOFFStreamer(MCContext &Context,
                               std::unique_ptr<MCAsmBackend> &&MAB,
                               std::unique_ptr<MCObjectWriter> &&OW,
                               std::unique_ptr<MCCodeEmitter> &&Emitter) {
  return new ARMWinCOFFStreamer(Context, std::move(MAB), std::move(Emitter),
                                std::move(OW));
}

namespace {
class ARMTargetWinCOFFStreamer : public llvm::ARMTargetStreamer {
public:
  ARMTargetWinCOFFStreamer(llvm::MCStreamer &S) : ARMTargetStreamer(S) {}

  ARMWinCOFFStreamer &getStreamer() {
    return static_cast<ARMWinCOFFStreamer &>(Streamer);
  }
  void emitThumbFunc(MCSymbol *Symbol) override;
  void emitCode16() override { getStreamer().setIsThumb(true); }
  void emitCode32() override { getStreamer().setIsThumb(false); }

  // ARM EHABI callbacks. Only driven for WinCE (ExceptionsType ==
  // ARM); on desktop Windows these directives were previously
  // silently dropped and remain so.
  void emitFnStart() override {
    if (getStreamer().isEHABI())
      getStreamer().emitFnStart();
  }
  void emitFnEnd() override {
    if (getStreamer().isEHABI())
      getStreamer().emitFnEnd();
  }
  void emitCantUnwind() override {
    if (getStreamer().isEHABI())
      getStreamer().emitCantUnwind();
  }
  void emitPersonality(const MCSymbol *Personality) override {
    if (getStreamer().isEHABI())
      getStreamer().emitPersonality(Personality);
  }
  void emitPersonalityIndex(unsigned Index) override {
    if (getStreamer().isEHABI())
      getStreamer().emitPersonalityIndex(Index);
  }
  void emitHandlerData() override {
    if (getStreamer().isEHABI())
      getStreamer().emitHandlerData();
  }
  void emitSetFP(MCRegister FpReg, MCRegister SpReg,
                 int64_t Offset) override {
    if (getStreamer().isEHABI())
      getStreamer().emitSetFP(FpReg, SpReg, Offset);
  }
  void emitMovSP(MCRegister Reg, int64_t Offset = 0) override {
    if (getStreamer().isEHABI())
      getStreamer().emitMovSP(Reg, Offset);
  }
  void emitPad(int64_t Offset) override {
    if (getStreamer().isEHABI())
      getStreamer().emitPad(Offset);
  }
  void emitRegSave(const SmallVectorImpl<MCRegister> &RegList,
                   bool IsVector) override {
    if (getStreamer().isEHABI())
      getStreamer().emitRegSave(RegList, IsVector);
  }
  void emitUnwindRaw(int64_t Offset,
                     const SmallVectorImpl<uint8_t> &Opcodes) override {
    if (getStreamer().isEHABI())
      getStreamer().emitUnwindRaw(Offset, Opcodes);
  }

  // The unwind codes on ARM Windows are documented at
  // https://docs.microsoft.com/en-us/cpp/build/arm-exception-handling
  void emitARMWinCFIAllocStack(unsigned Size, bool Wide) override;
  void emitARMWinCFISaveRegMask(unsigned Mask, bool Wide) override;
  void emitARMWinCFISaveSP(unsigned Reg) override;
  void emitARMWinCFISaveFRegs(unsigned First, unsigned Last) override;
  void emitARMWinCFISaveLR(unsigned Offset) override;
  void emitARMWinCFIPrologEnd(bool Fragment) override;
  void emitARMWinCFINop(bool Wide) override;
  void emitARMWinCFIEpilogStart(unsigned Condition) override;
  void emitARMWinCFIEpilogEnd() override;
  void emitARMWinCFICustom(unsigned Opcode) override;

private:
  void emitARMWinUnwindCode(unsigned UnwindCode, int Reg, int Offset);
};

void ARMTargetWinCOFFStreamer::emitThumbFunc(MCSymbol *Symbol) {
  getStreamer().getAssembler().setIsThumbFunc(Symbol);
  // .thumb_func immediately precedes the function label (and the
  // .fnstart that follows it), so the current function is Thumb
  // even if no .code 16 was seen (hand-written assembly).
  getStreamer().setIsThumb(true);
}

// Helper function to common out unwind code setup for those codes that can
// belong to both prolog and epilog.
void ARMTargetWinCOFFStreamer::emitARMWinUnwindCode(unsigned UnwindCode,
                                                    int Reg, int Offset) {
  auto &S = getStreamer();
  WinEH::FrameInfo *CurFrame = S.EnsureValidWinFrameInfo(SMLoc());
  if (!CurFrame)
    return;
  MCSymbol *Label = S.emitCFILabel();
  auto Inst = WinEH::Instruction(UnwindCode, Label, Reg, Offset);
  if (S.isInEpilogCFI())
    S.getCurrentWinEpilog()->Instructions.push_back(Inst);
  else
    CurFrame->Instructions.push_back(Inst);
}

void ARMTargetWinCOFFStreamer::emitARMWinCFIAllocStack(unsigned Size,
                                                       bool Wide) {
  unsigned Op = Win64EH::UOP_AllocSmall;
  if (!Wide) {
    if (Size / 4 > 0xffff)
      Op = Win64EH::UOP_AllocHuge;
    else if (Size / 4 > 0x7f)
      Op = Win64EH::UOP_AllocLarge;
  } else {
    Op = Win64EH::UOP_WideAllocMedium;
    if (Size / 4 > 0xffff)
      Op = Win64EH::UOP_WideAllocHuge;
    else if (Size / 4 > 0x3ff)
      Op = Win64EH::UOP_WideAllocLarge;
  }
  emitARMWinUnwindCode(Op, -1, Size);
}

void ARMTargetWinCOFFStreamer::emitARMWinCFISaveRegMask(unsigned Mask,
                                                        bool Wide) {
  assert(Mask != 0);
  int Lr = (Mask & 0x4000) ? 1 : 0;
  Mask &= ~0x4000;
  if (Wide)
    assert((Mask & ~0x1fff) == 0);
  else
    assert((Mask & ~0x00ff) == 0);
  if (Mask && ((Mask + (1 << 4)) & Mask) == 0) {
    if (Wide && (Mask & 0x1000) == 0 && (Mask & 0xff) == 0xf0) {
      // One continuous range from r4 to r8-r11
      for (int I = 11; I >= 8; I--) {
        if (Mask & (1 << I)) {
          emitARMWinUnwindCode(Win64EH::UOP_WideSaveRegsR4R11LR, I, Lr);
          return;
        }
      }
      // If it actually was from r4 to r4-r7, continue below.
    } else if (!Wide) {
      // One continuous range from r4 to r4-r7
      for (int I = 7; I >= 4; I--) {
        if (Mask & (1 << I)) {
          emitARMWinUnwindCode(Win64EH::UOP_SaveRegsR4R7LR, I, Lr);
          return;
        }
      }
      llvm_unreachable("logic error");
    }
  }
  Mask |= Lr << 14;
  if (Wide)
    emitARMWinUnwindCode(Win64EH::UOP_WideSaveRegMask, Mask, 0);
  else
    emitARMWinUnwindCode(Win64EH::UOP_SaveRegMask, Mask, 0);
}

void ARMTargetWinCOFFStreamer::emitARMWinCFISaveSP(unsigned Reg) {
  emitARMWinUnwindCode(Win64EH::UOP_SaveSP, Reg, 0);
}

void ARMTargetWinCOFFStreamer::emitARMWinCFISaveFRegs(unsigned First,
                                                      unsigned Last) {
  assert(First <= Last);
  assert(First >= 16 || Last < 16);
  assert(First <= 31 && Last <= 31);
  if (First == 8)
    emitARMWinUnwindCode(Win64EH::UOP_SaveFRegD8D15, Last, 0);
  else if (First <= 15)
    emitARMWinUnwindCode(Win64EH::UOP_SaveFRegD0D15, First, Last);
  else
    emitARMWinUnwindCode(Win64EH::UOP_SaveFRegD16D31, First, Last);
}

void ARMTargetWinCOFFStreamer::emitARMWinCFISaveLR(unsigned Offset) {
  emitARMWinUnwindCode(Win64EH::UOP_SaveLR, 0, Offset);
}

void ARMTargetWinCOFFStreamer::emitARMWinCFINop(bool Wide) {
  if (Wide)
    emitARMWinUnwindCode(Win64EH::UOP_WideNop, -1, 0);
  else
    emitARMWinUnwindCode(Win64EH::UOP_Nop, -1, 0);
}

void ARMTargetWinCOFFStreamer::emitARMWinCFIPrologEnd(bool Fragment) {
  auto &S = getStreamer();
  WinEH::FrameInfo *CurFrame = S.EnsureValidWinFrameInfo(SMLoc());
  if (!CurFrame)
    return;

  MCSymbol *Label = S.emitCFILabel();
  CurFrame->PrologEnd = Label;
  WinEH::Instruction Inst =
      WinEH::Instruction(Win64EH::UOP_End, /*Label=*/nullptr, -1, 0);
  auto it = CurFrame->Instructions.begin();
  CurFrame->Instructions.insert(it, Inst);
  CurFrame->Fragment = Fragment;
}

void ARMTargetWinCOFFStreamer::emitARMWinCFIEpilogStart(unsigned Condition) {
  auto &S = getStreamer();
  WinEH::FrameInfo *CurFrame = S.EnsureValidWinFrameInfo(SMLoc());
  if (!CurFrame)
    return;

  S.emitWinCFIBeginEpilogue();
  if (S.isInEpilogCFI()) {
    S.getCurrentWinEpilog()->Condition = Condition;
  }
}

void ARMTargetWinCOFFStreamer::emitARMWinCFIEpilogEnd() {
  auto &S = getStreamer();
  WinEH::FrameInfo *CurFrame = S.EnsureValidWinFrameInfo(SMLoc());
  if (!CurFrame)
    return;

  if (S.isInEpilogCFI()) {
    std::vector<WinEH::Instruction> &Epilog =
        S.getCurrentWinEpilog()->Instructions;

    unsigned UnwindCode = Win64EH::UOP_End;
    if (!Epilog.empty()) {
      WinEH::Instruction EndInstr = Epilog.back();
      if (EndInstr.Operation == Win64EH::UOP_Nop) {
        UnwindCode = Win64EH::UOP_EndNop;
        Epilog.pop_back();
      } else if (EndInstr.Operation == Win64EH::UOP_WideNop) {
        UnwindCode = Win64EH::UOP_WideEndNop;
        Epilog.pop_back();
      }
    }

    WinEH::Instruction Inst = WinEH::Instruction(UnwindCode, nullptr, -1, 0);
    S.getCurrentWinEpilog()->Instructions.push_back(Inst);
  }
  S.emitWinCFIEndEpilogue();
}

void ARMTargetWinCOFFStreamer::emitARMWinCFICustom(unsigned Opcode) {
  emitARMWinUnwindCode(Win64EH::UOP_Custom, 0, Opcode);
}

} // end anonymous namespace

MCTargetStreamer *llvm::createARMObjectTargetWinCOFFStreamer(MCStreamer &S) {
  return new ARMTargetWinCOFFStreamer(S);
}
