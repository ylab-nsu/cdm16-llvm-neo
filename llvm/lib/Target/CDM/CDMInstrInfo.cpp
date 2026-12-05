//
// Created by ilya on 21.11.23.
//

#include "CDMInstrInfo.h"

#include "llvm/CodeGen/MachineFrameInfo.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/CodeGen/MachineOperand.h"
#include "llvm/CodeGen/Register.h"
#include "llvm/MC/MCDwarf.h"
#include "llvm/Support/ErrorHandling.h"

#include "MCTargetDesc/CDMMCTargetDesc.h"

#define GET_INSTRINFO_CTOR_DTOR
#include "CDMGenInstrInfo.inc"

namespace llvm {

CDMInstrInfo::CDMInstrInfo()
    : CDMGenInstrInfo(CDM::PseudoCallAdjustStackDown,
                      CDM::PseudoCallAdjustStackUp) {}

static MachineMemOperand *getStackMemOperand(MachineBasicBlock &MBB, int FI,
                                             MachineMemOperand::Flags Flags) {
  MachineFunction &MF = *MBB.getParent();
  MachineFrameInfo &MFI = MF.getFrameInfo();

  return MF.getMachineMemOperand(MachinePointerInfo::getFixedStack(MF, FI),
                                 Flags, MFI.getObjectSize(FI),
                                 MFI.getObjectAlign(FI));
}

void CDMInstrInfo::storeRegToStackSlot(MachineBasicBlock &MBB,
                                       MachineBasicBlock::iterator I,
                                       Register SrcReg, bool IsKill, int FI,
                                       const TargetRegisterClass *RC,
                                       const TargetRegisterInfo *TRI,
                                       Register VReg,
                                       MachineInstr::MIFlag Flags) const {
  DebugLoc DL;
  MachineMemOperand *MMO =
      getStackMemOperand(MBB, FI, MachineMemOperand::MOStore);

  BuildMI(MBB, I, DL, get(CDM::PseudoStoreFrameWord))
      .addReg(SrcReg, getKillRegState(IsKill))
      .addFrameIndex(FI)
      .addImm(0)
      .addMemOperand(MMO);
}

void CDMInstrInfo::loadRegFromStackSlot(MachineBasicBlock &MBB,
                                        MachineBasicBlock::iterator MI,
                                        Register DestReg, int FrameIndex,
                                        const TargetRegisterClass *RC,
                                        const TargetRegisterInfo *TRI,
                                        Register VReg,
                                        MachineInstr::MIFlag Flags) const {
  DebugLoc DL;
  if (MI != MBB.end())
    DL = MI->getDebugLoc();
  MachineMemOperand *MMO =
      getStackMemOperand(MBB, FrameIndex, MachineMemOperand::MOLoad);

  BuildMI(MBB, MI, DL, get(CDM::PseudoLoadFrameWord), DestReg)
      .addFrameIndex(FrameIndex)
      .addImm(0)
      .addMemOperand(MMO);
}

void CDMInstrInfo::copyPhysReg(MachineBasicBlock &MBB,
                               MachineBasicBlock::iterator MI,
                               const DebugLoc &DL, Register DestReg,
                               Register SrcReg, bool KillSrc,
                               bool RenamableDest, bool RenamableSrc) const {
  if (SrcReg == CDM::SP) {
    assert(CDM::CPURegsRegClass.contains(DestReg) &&
           "Cannot copy SP to special register");

    BuildMI(MBB, MI, DL, get(CDM::LDSP), DestReg);
    return;
  }
  if (DestReg == CDM::SP) {
    assert(CDM::CPURegsRegClass.contains(SrcReg) &&
           "Cannot copy a special register to SP");

    BuildMI(MBB, MI, DL, get(CDM::STSP))
        .addReg(SrcReg, getKillRegState(KillSrc));
    return;
  }

  if (SrcReg == CDM::PSR) {
    assert(CDM::CPURegsRegClass.contains(DestReg) &&
           "Cannot copy PSR to special register");

    BuildMI(MBB, MI, DL, get(CDM::LDPS), DestReg);
    return;
  }
  if (DestReg == CDM::PSR) {
    assert(CDM::CPURegsRegClass.contains(SrcReg) &&
           "Cannot copy a special register to PSR");

    BuildMI(MBB, MI, DL, get(CDM::STPS))
        .addReg(SrcReg, getKillRegState(KillSrc));
    return;
  }

  assert(CDM::CPURegsRegClass.contains(SrcReg) &&
         CDM::CPURegsRegClass.contains(DestReg) &&
         "Impossible reg-to-reg copy");
  BuildMI(MBB, MI, DL, get(CDM::MOVE), DestReg)
      .addReg(SrcReg, getKillRegState(KillSrc));
}

void CDMInstrInfo::adjustStackPtr(int64_t Amount, MachineBasicBlock &MBB,
                                  MachineBasicBlock::iterator I,
                                  const DebugLoc &DL, int64_t *CFAOffset,
                                  MachineInstr::MIFlag Flag) const {
  if (Amount == 0) {
    return;
  }

  auto EmitAdjustment = [&](int64_t Step) {
    BuildMI(MBB, I, DL, get(CDM::ADDSPImm9)).addImm(Step).setMIFlag(Flag);

    if (!CFAOffset) {
      return;
    }

    *CFAOffset -= Step;

    MachineFunction &MF = *MBB.getParent();
    unsigned Index =
        MF.addFrameInst(MCCFIInstruction::cfiDefCfaOffset(nullptr, *CFAOffset));

    BuildMI(MBB, I, DL, get(TargetOpcode::CFI_INSTRUCTION))
        .addCFIIndex(Index)
        .setMIFlag(Flag);
  };

  const int64_t ImmLimit = Amount < 0 ? -1024 : 1022;
  int64_t Rest = Amount;

  for (; Rest < -1024 || Rest >= 1024; Rest -= ImmLimit) {
    EmitAdjustment(ImmLimit);
  }

  EmitAdjustment(Rest);
}

bool CDMInstrInfo::expandPostRAPseudo(MachineInstr &MI) const {
  MachineBasicBlock &MBB = *MI.getParent();

  switch (MI.getDesc().getOpcode()) {
  default:
    return false;
  case CDM::PseudoBCondRI:
  case CDM::PseudoBCondRR:
    expandBCond(MBB, MI);
    break;
  case CDM::SHL_EXT32:
  case CDM::SHR_EXT32:
  case CDM::SHRA_EXT32:
  case CDM::SHL_EXT64:
  case CDM::SHR_EXT64:
  case CDM::SHRA_EXT64:
    expandShiftExt(MBB, MI);
    break;
  case CDM::PseudoAddExt32:
  case CDM::PseudoSubExt32:
    expandArithExt(MBB, MI);
    break;
  }

  MBB.erase(MI);
  return true;
}

void CDMInstrInfo::expandBCond(MachineBasicBlock &MBB, MachineInstr &MI) const {

  DebugLoc DL = MI.getDebugLoc();

  auto CondCode = MI.getOperand(0);
  auto LHS = MI.getOperand(1);
  auto RHS = MI.getOperand(2);
  auto Target = MI.getOperand(3);

  // TODO: Implement optimizations

  MIBundleBuilder Bundler = MIBundleBuilder(MBB, MI);

  if (MI.getOpcode() == CDM::PseudoBCondRR) {
    Bundler.append(
        BuildMI(*MBB.getParent(), DL, get(CDM::CMPReg)).add(LHS).add(RHS));
  } else {
    Bundler.append(
        BuildMI(*MBB.getParent(), DL, get(CDM::CMPImm6)).add(LHS).add(RHS));
  }

  Bundler.append(BuildMI(*MBB.getParent(), DL, get(CDM::BCondImm9))
                     .add(CondCode)
                     .addMBB(Target.getMBB()));

  finalizeBundle(MBB, Bundler.begin(), Bundler.end());
}

// Expands shift_EXT pseudos into shift-rotate chains
void CDMInstrInfo::expandShiftExt(MachineBasicBlock &MBB,
                                  MachineInstr &MI) const {
  MachineFunction &MF = *MBB.getParent();
  DebugLoc DL = MI.getDebugLoc();

  unsigned HeadOpc;
  unsigned TailOpc;
  int RegCount;
  bool HeadIsLo;
  switch (MI.getOpcode()) {
  default:
    llvm_unreachable("Unknown shift operation");
  case CDM::SHL_EXT32:
    HeadOpc = CDM::SHL;
    TailOpc = CDM::RCL;
    RegCount = 2;
    HeadIsLo = true;
    break;
  case CDM::SHR_EXT32:
    HeadOpc = CDM::SHR;
    TailOpc = CDM::RCR;
    RegCount = 2;
    HeadIsLo = false;
    break;
  case CDM::SHRA_EXT32:
    HeadOpc = CDM::SHRA;
    TailOpc = CDM::RCR;
    RegCount = 2;
    HeadIsLo = false;
    break;
  case CDM::SHL_EXT64:
    HeadOpc = CDM::SHL;
    TailOpc = CDM::RCL;
    RegCount = 4;
    HeadIsLo = true;
    break;
  case CDM::SHR_EXT64:
    HeadOpc = CDM::SHR;
    TailOpc = CDM::RCR;
    RegCount = 4;
    HeadIsLo = false;
    break;
  case CDM::SHRA_EXT64:
    HeadOpc = CDM::SHRA;
    TailOpc = CDM::RCR;
    RegCount = 4;
    HeadIsLo = false;
    break;
  }

  SmallVector<MachineOperand *, 4> DstRegs;
  SmallVector<MachineOperand *, 4> SrcRegs;

  for (int I = 0; I < RegCount; I++) {
    DstRegs.push_back(&MI.getOperand(I));
  }

  for (int I = 0; I < RegCount; I++) {
    SrcRegs.push_back(&MI.getOperand(RegCount + I));
  }

  // Bundle up the chain because a move inserted between its elements may break
  // it.
  MIBundleBuilder Bundler = MIBundleBuilder(MBB, MI);
  if (HeadIsLo) {
    Bundler.append(BuildMI(MF, DL, get(HeadOpc), DstRegs[0]->getReg())
                       .addReg(SrcRegs[0]->getReg())
                       .addImm(1));
    for (int I = 1; I < RegCount - 1; I++) {
      Bundler.append(BuildMI(MF, DL, get(TailOpc), DstRegs[I]->getReg())
                         .addReg(SrcRegs[I]->getReg())
                         .addImm(1));
    }
    Bundler.append(
        BuildMI(MF, DL, get(TailOpc), DstRegs[RegCount - 1]->getReg())
            .add(*SrcRegs[RegCount - 1])
            .addImm(1));
  } else {
    Bundler.append(
        BuildMI(MF, DL, get(HeadOpc), DstRegs[RegCount - 1]->getReg())
            .addReg(SrcRegs[RegCount - 1]->getReg())
            .addImm(1));
    for (int I = RegCount - 2; I > 0; I--) {
      Bundler.append(BuildMI(MF, DL, get(TailOpc), DstRegs[I]->getReg())
                         .addReg(SrcRegs[I]->getReg())
                         .addImm(1));
    }
    Bundler.append(BuildMI(MF, DL, get(TailOpc), DstRegs[0]->getReg())
                       .add(*SrcRegs[0])
                       .addImm(1));
  }

  finalizeBundle(MBB, Bundler.begin(), Bundler.end());
}

// Expands PseudoAddExt32 and PseudoSubExt32 pseudos into add+addc and sub+subc
// pairs.
void CDMInstrInfo::expandArithExt(MachineBasicBlock &MBB,
                                  MachineInstr &MI) const {
  MachineFunction &MF = *MBB.getParent();
  DebugLoc DL = MI.getDebugLoc();

  unsigned HeadOpc;
  unsigned TailOpc;
  switch (MI.getOpcode()) {
  default:
    llvm_unreachable("Unknown arithmetic operation");
  case CDM::PseudoAddExt32:
    HeadOpc = CDM::ADD;
    TailOpc = CDM::ADDC;
    break;
  case CDM::PseudoSubExt32:
    HeadOpc = CDM::SUB;
    TailOpc = CDM::SUBC;
    break;
  }

  SmallVector<MachineOperand *, 2> DstRegs;
  SmallVector<MachineOperand *, 4> SrcRegs;
  for (int I = 0; I < 2; I++) {
    DstRegs.push_back(&MI.getOperand(I));
  }
  for (int I = 2; I < 6; I++) {
    SrcRegs.push_back(&MI.getOperand(I));
  }

  // Bundle up the chain because a move inserted between its elements may break
  // it.
  MIBundleBuilder Bundler = MIBundleBuilder(MBB, MI);
  Bundler.append(BuildMI(MF, DL, get(HeadOpc), DstRegs[0]->getReg())
                     .addReg(SrcRegs[0]->getReg())
                     .addReg(SrcRegs[2]->getReg()));
  Bundler.append(BuildMI(MF, DL, get(TailOpc), DstRegs[1]->getReg())
                     .addReg(SrcRegs[1]->getReg())
                     .addReg(SrcRegs[3]->getReg()));
  finalizeBundle(MBB, Bundler.begin(), Bundler.end());
}

} // namespace llvm
