/** @file
  Hardened AArch64 default exception handler with recursion guard, safe RAM
  validation, bounded backtrace/stack dump, and automatic warm reset.

  Copyright (c) 2008 - 2010, Apple Inc. All rights reserved.<BR>
  Copyright (c) 2011 - 2014, ARM Ltd. All rights reserved.<BR>

  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Uefi.h>
#ifdef PABL_NP05J_DXE_TRIAL
#include <Pi/PiBootMode.h>
#include <Pi/PiHob.h>
#include <Guid/MemoryAllocationHob.h>
#include <Library/BaseMemoryLib.h>
#include <Library/HobLib.h>
#include <Library/Np05jDxeTrialDiagnostics.h>
#endif
#include <Library/ArmGenericTimerCounterLib.h>
#include <Library/ArmLib.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/PeCoffGetEntryPointLib.h>
#include <Library/PlatformMemoryMapLib.h>
#include <Library/PrintLib.h>
#include <Library/ResetSystemLib.h>
#include <Library/SerialPortLib.h>
#if defined(USE_SCREEN_FOR_SERIAL_OUTPUT) && (USE_SCREEN_FOR_SERIAL_OUTPUT == 1)
#include <Library/FrameBufferSerialPortLib.h>
#endif
#include <Library/UefiLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>

#include <Protocol/DebugSupport.h>

#define EXC_PRINT_BUF_SIZE   256
#define MAX_BACKTRACE_FRAMES 24

#define EXC_RESET_HOLD_SECONDS  5U  // A hardware watchdog may reset sooner.

STATIC CONST CHAR8 *CONST gExceptionTypeString[] = {
  "Synchronous",
  "IRQ",
  "FIQ",
  "SError"
};

STATIC volatile UINT32 mExceptionDepth = 0;

CHAR8 *
GetImageName (
  IN  UINTN  FaultAddress,
  OUT UINTN  *ImageBase,
  OUT UINTN  *PeCoffSizeOfHeaders
  );

STATIC
VOID
EFIAPI
ExcPrint (
  IN CONST CHAR8  *Format,
  ...
  )
{
  CHAR8    Buffer[EXC_PRINT_BUF_SIZE];
  VA_LIST  Marker;
  UINTN    CharCount;

  VA_START (Marker, Format);
  CharCount = AsciiVSPrint (Buffer, sizeof (Buffer), Format, Marker);
  VA_END (Marker);

  if (CharCount > 0) {
#if defined(USE_SCREEN_FOR_SERIAL_OUTPUT) && (USE_SCREEN_FOR_SERIAL_OUTPUT == 1)
    SerialPortWriteCritical ((UINT8 *)Buffer, CharCount);
#else
    SerialPortWrite ((UINT8 *)Buffer, CharCount);
#endif
  }
}

#ifndef PABL_NP05J_DXE_TRIAL
STATIC
BOOLEAN
IsSafeRamPointer (
  IN UINT64  Addr,
  IN UINT64  Len
  )
{
  ARM_MEMORY_REGION_DESCRIPTOR_EX  *MemMap;
  UINT64                           End;

  if (Addr == 0 || Len == 0 || (Addr & 0x7ULL) != 0) {
    return FALSE;
  }

  End = Addr + Len;
  if (End < Addr) {
    return FALSE;
  }

  MemMap = GetPlatformMemoryMap ();
  if (MemMap == NULL) {
    return FALSE;
  }

  while (MemMap->Length != 0) {
    if (MemMap->HobOption != NoHob &&
        MemMap->ResourceType == EFI_RESOURCE_SYSTEM_MEMORY &&
        (MemMap->ArmAttributes == WRITE_BACK ||
         MemMap->ArmAttributes == WRITE_THROUGH) &&
        Addr >= MemMap->Address &&
        End <= (MemMap->Address + MemMap->Length)) {
      return TRUE;
    }
    MemMap++;
  }

  return FALSE;
}
#endif

STATIC
VOID
DescribeInstructionOrDataAbort (
  IN CONST CHAR8  *AbortType,
  IN UINTN        Iss
  )
{
  CONST CHAR8  *AbortCause;

  switch (Iss & 0x3f) {
    case 0x0: AbortCause = "Address size fault, zeroth level of translation or translation table base register";
      break;
    case 0x1: AbortCause = "Address size fault, first level";
      break;
    case 0x2: AbortCause = "Address size fault, second level";
      break;
    case 0x3: AbortCause = "Address size fault, third level";
      break;
    case 0x4: AbortCause = "Translation fault, zeroth level";
      break;
    case 0x5: AbortCause = "Translation fault, first level";
      break;
    case 0x6: AbortCause = "Translation fault, second level";
      break;
    case 0x7: AbortCause = "Translation fault, third level";
      break;
    case 0x9: AbortCause = "Access flag fault, first level";
      break;
    case 0xa: AbortCause = "Access flag fault, second level";
      break;
    case 0xb: AbortCause = "Access flag fault, third level";
      break;
    case 0xd: AbortCause = "Permission fault, first level";
      break;
    case 0xe: AbortCause = "Permission fault, second level";
      break;
    case 0xf: AbortCause = "Permission fault, third level";
      break;
    case 0x10: AbortCause = "Synchronous external abort";
      break;
    case 0x18: AbortCause = "Synchronous parity error on memory access";
      break;
    case 0x11: AbortCause = "Asynchronous external abort";
      break;
    case 0x19: AbortCause = "Asynchronous parity error on memory access";
      break;
    case 0x14: AbortCause = "Synchronous external abort on translation table walk, zeroth level";
      break;
    case 0x15: AbortCause = "Synchronous external abort on translation table walk, first level";
      break;
    case 0x16: AbortCause = "Synchronous external abort on translation table walk, second level";
      break;
    case 0x17: AbortCause = "Synchronous external abort on translation table walk, third level";
      break;
    case 0x1c: AbortCause = "Synchronous parity error on memory access on translation table walk, zeroth level";
      break;
    case 0x1d: AbortCause = "Synchronous parity error on memory access on translation table walk, first level";
      break;
    case 0x1e: AbortCause = "Synchronous parity error on memory access on translation table walk, second level";
      break;
    case 0x1f: AbortCause = "Synchronous parity error on memory access on translation table walk, third level";
      break;
    case 0x21: AbortCause = "Alignment fault";
      break;
    case 0x22: AbortCause = "Debug event";
      break;
    case 0x30: AbortCause = "TLB conflict abort";
      break;
    case 0x33:
    case 0x34: AbortCause = "IMPLEMENTATION DEFINED";
      break;
    case 0x35:
    case 0x36: AbortCause = "Domain fault";
      break;
    default: AbortCause = "Unknown";
      break;
  }

  ExcPrint ("%a: %a\n", AbortType, AbortCause);
}

STATIC
VOID
DescribeExceptionSyndrome (
  IN UINT64  Esr
  )
{
  CONST CHAR8  *Message;
  UINTN        Ec;
  UINTN        Iss;

  Ec  = (UINTN)(Esr >> 26);
  Iss = (UINTN)(Esr & 0x00ffffffULL);

  switch (Ec) {
    case 0x15: Message = "SVC executed in AArch64";
      break;
    case 0x20:
    case 0x21: DescribeInstructionOrDataAbort ("Instruction abort", Iss);
      return;
    case 0x22: Message = "PC alignment fault";
      break;
    case 0x23: Message = "SP alignment fault";
      break;
    case 0x24:
    case 0x25: DescribeInstructionOrDataAbort ("Data abort", Iss);
      return;
    default:
      return;
  }

  ExcPrint ("%a\n", Message);
}

#ifndef PABL_NP05J_DXE_TRIAL
STATIC
CONST CHAR8 *
BaseName (
  IN  CONST CHAR8  *FullName
  )
{
  CONST CHAR8  *Str;

  if (FullName == NULL || *FullName == '\0') {
    return "";
  }

  Str = FullName + AsciiStrLen (FullName);
  while (--Str > FullName) {
    if ((*Str == '/') || (*Str == '\\')) {
      return Str + 1;
    }
  }

  return Str;
}
#endif

#ifdef PABL_NP05J_DXE_TRIAL
typedef struct {
  UINT64    Number;
  EFI_GUID  FileGuid;
  UINT64    Base;
  UINT64    Entry;
  UINT64    Sp;
} TRIAL_IMAGE_START;

typedef struct {
  UINT64  Number;
  UINT64  Status;
  UINT64  Sp;
} TRIAL_IMAGE_DONE;

// CoreDispatcher is the sole writer. Publish each snapshot only after all
// fields have been stored so an EL1 exception sees the last complete record.
STATIC TRIAL_IMAGE_START  mTrialStart[2];
STATIC TRIAL_IMAGE_DONE   mTrialDone[2];
STATIC volatile UINT32   mTrialStartSlot;
STATIC volatile UINT32   mTrialDoneSlot;

volatile UINT32  gNp05jDxeTrialDispatchStep;

UINT64
EFIAPI
Np05jDxeTrialRecordStart (
  IN CONST EFI_GUID  *FileGuid,
  IN UINTN           ImageBase,
  IN UINTN           EntryPoint,
  IN UINT64          Sp
  )
{
  UINT32             Current;
  TRIAL_IMAGE_START  *Start;

  Current         = mTrialStartSlot;
  Start           = &mTrialStart[Current ^ 1U];
  Start->Number   = mTrialStart[Current].Number + 1;
  Start->FileGuid = *FileGuid;
  Start->Base     = ImageBase;
  Start->Entry    = EntryPoint;
  Start->Sp       = Sp;
  MemoryFence ();
  mTrialStartSlot = Current ^ 1U;
  return Start->Number;
}

VOID
EFIAPI
Np05jDxeTrialRecordDone (
  IN UINT64      Number,
  IN EFI_STATUS  Status,
  IN UINT64      Sp
  )
{
  UINT32            Next;
  TRIAL_IMAGE_DONE  *Done;

  Next         = mTrialDoneSlot ^ 1U;
  Done         = &mTrialDone[Next];
  Done->Number = Number;
  Done->Status = (UINT64)Status;
  Done->Sp     = Sp;
  MemoryFence ();
  mTrialDoneSlot = Next;
}

STATIC
VOID
ReportTrialLastDispatch (
  VOID
  )
{
  STATIC CONST CHAR8  *CONST StepNames[] = {
    [Np05jDxeTrialDispNone]          = "NONE",
    [Np05jDxeTrialDispEnter]         = "DISP_ENTER",
    [Np05jDxeTrialDispQueueCheck]    = "QUEUE_CHECK",
    [Np05jDxeTrialDispQueueReady]    = "QUEUE_READY",
    [Np05jDxeTrialDispPreStartImage] = "PRE_START_IMAGE"
  };
  UINT32  Step;

  Step = gNp05jDxeTrialDispatchStep;
  ExcPrint ("[DXE_TRIAL] DISP_LAST=%a\n", (Step < ARRAY_SIZE (StepNames)) ? StepNames[Step] : "UNKNOWN");
}

STATIC
VOID
ReportTrialLastImage (
  VOID
  )
{
  UINT32                   StartSlot;
  UINT32                   DoneSlot;
  CONST TRIAL_IMAGE_START  *Start;
  CONST TRIAL_IMAGE_DONE   *Done;

  StartSlot = mTrialStartSlot;
  DoneSlot  = mTrialDoneSlot;
  MemoryFence ();
  Start = &mTrialStart[StartSlot];
  Done  = &mTrialDone[DoneSlot];
  ExcPrint (
    "[DXE_TRIAL] LAST=START(n=%lu guid=%g base=%016lx entry=%016lx sp=%016lx)\n"
    "DONE(n=%lu status=%016lx sp=%016lx)\n",
    Start->Number, &Start->FileGuid, Start->Base, Start->Entry, Start->Sp,
    Done->Number, Done->Status, Done->Sp
    );
}

#define TRIAL_STACK_BYTES       128U
#define TRIAL_STACK_ROW_BYTES   32U
#define TRIAL_PAR_PA_MASK       0x000FFFFFFFFFF000ULL

STATIC_ASSERT (TRIAL_STACK_BYTES <= EFI_PAGE_SIZE, "Stack sample must span at most two pages");
STATIC_ASSERT (TRIAL_STACK_BYTES % TRIAL_STACK_ROW_BYTES == 0, "Stack sample must fill whole rows");

typedef struct {
  UINT64  Base;
  UINT64  End;
} TRIAL_RANGE;

STATIC TRIAL_RANGE       mTrialDxeCore;
STATIC TRIAL_RANGE       mTrialDxeStack;
STATIC TRIAL_RANGE       mTrialOldStack;
STATIC volatile BOOLEAN  mTrialHobsCached;

STATIC
VOID
SetTrialRange (
  OUT TRIAL_RANGE  *Range,
  IN  UINT64       Base,
  IN  UINT64       Length
  )
{
  if ((Base != 0) && (Length != 0) && (Length <= MAX_UINT64 - Base)) {
    Range->Base = Base;
    Range->End  = Base + Length;
  }
}

STATIC
VOID
CacheTrialBootInfo (
  VOID
  )
{
  // FILE_GUID in MU_BASECORE/MdeModulePkg/Core/Dxe/DxeMain.inf.
  STATIC CONST EFI_GUID                   DxeCoreGuid = {
    0xd6a2cb7f, 0x6a18, 0x4e2f, { 0xb4, 0x3b, 0x99, 0x20, 0xa7, 0x33, 0x70, 0x0a }
  };
  EFI_PEI_HOB_POINTERS                    Hob;
  CONST EFI_HOB_MEMORY_ALLOCATION_HEADER  *Allocation;
  CONST ARM_MEMORY_REGION_DESCRIPTOR_EX   *Region;

  // DxeCore and ArmCpuDxe link separate copies of this library. Cache the
  // loader's HOB values in each copy during normal initialization.
  Hob.Raw = GetHobList ();
  while ((Hob.Raw != NULL) && ((Hob.Raw = GetNextHob (EFI_HOB_TYPE_MEMORY_ALLOCATION, Hob.Raw)) != NULL)) {
    if (GET_HOB_LENGTH (Hob) >= sizeof (EFI_HOB_MEMORY_ALLOCATION)) {
      Allocation = &Hob.MemoryAllocation->AllocDescriptor;
      if (CompareGuid (&Allocation->Name, &gEfiHobMemoryAllocStackGuid)) {
        SetTrialRange (&mTrialDxeStack, Allocation->MemoryBaseAddress, Allocation->MemoryLength);
      } else if ((GET_HOB_LENGTH (Hob) >= sizeof (EFI_HOB_MEMORY_ALLOCATION_MODULE)) &&
                 CompareGuid (&Allocation->Name, &gEfiHobMemoryAllocModuleGuid) &&
                 CompareGuid (&Hob.MemoryAllocationModule->ModuleName, &DxeCoreGuid)) {
        SetTrialRange (&mTrialDxeCore, Allocation->MemoryBaseAddress, Allocation->MemoryLength);
      }
    }
    Hob.Raw = GET_NEXT_HOB (Hob);
  }

  for (Region = GetPlatformMemoryMap (); (Region != NULL) && (Region->Length != 0); Region++) {
    if ((Region->ResourceType == EFI_RESOURCE_SYSTEM_MEMORY) &&
        (Region->ArmAttributes == WRITE_BACK_XN) &&
        (AsciiStrCmp (Region->Name, "UEFI Stack") == 0)) {
      SetTrialRange (&mTrialOldStack, Region->Address, Region->Length);
      break;
    }
  }

  MemoryFence ();
  mTrialHobsCached = TRUE;
}

STATIC
BOOLEAN
TrialRangeContains (
  IN CONST TRIAL_RANGE  *Range,
  IN UINT64             Address,
  IN UINT64             Length
  )
{
  return (Address >= Range->Base) && (Address < Range->End) &&
         (Length <= Range->End - Address);
}

STATIC
BOOLEAN
TrialStackPageReadable (
  IN UINT64  Address
  )
{
  UINT64  SavedPar;
  UINT64  Par;

  // Use an EL1 read probe with the current PAN check. It does not load from
  // Address. Require identity-mapped normal WB RAM for the diagnostic reads.
  __asm__ __volatile__ (
    "mrs %0, par_el1\n\tat s1e1rp, %2\n\tisb\n\tmrs %1, par_el1\n\tmsr par_el1, %0\n\tisb"
    : "=&r" (SavedPar), "=&r" (Par)
    : "r" (Address)
    : "memory"
    );
  return ((Par & BIT0) == 0) && ((Par & TRIAL_PAR_PA_MASK) == (Address & TRIAL_PAR_PA_MASK)) &&
         ((Par >> 56) == 0xFFU);
}

STATIC
BOOLEAN
ReportTrialStackWindow (
  IN UINT64       Address,
  IN CONST CHAR8  *Header
  )
{
  STATIC CONST CHAR8    Hex[] = "0123456789ABCDEF";
  UINT64                Last;
  CONST volatile UINT8  *Stack;
  UINT8                 Bytes[TRIAL_STACK_BYTES];
  CHAR8                 Line[TRIAL_STACK_ROW_BYTES * 2 + TRIAL_STACK_ROW_BYTES / 8];
  UINTN                 Offset;
  UINTN                 Index;
  CHAR8                 *Out;
  UINT8                 Byte;

  // A 128-byte window spans at most two minimum-size (4 KiB) granules.
  // Check every covered page before reading any stack byte.
  Last = Address + TRIAL_STACK_BYTES - 1;
  if (!TrialStackPageReadable (Address) ||
      ((Address / EFI_PAGE_SIZE != Last / EFI_PAGE_SIZE) && !TrialStackPageReadable (Last))) {
    return FALSE;
  }

  Stack = (CONST volatile UINT8 *)(UINTN)Address;
  for (Index = 0; Index < TRIAL_STACK_BYTES; Index++) {
    Bytes[Index] = Stack[Index];
  }

  ExcPrint (Header, TRIAL_STACK_BYTES);
  for (Offset = 0; Offset < TRIAL_STACK_BYTES; Offset += TRIAL_STACK_ROW_BYTES) {
    Out = Line;
    for (Index = 0; Index < TRIAL_STACK_ROW_BYTES; Index++) {
      if ((Index != 0) && ((Index % 8) == 0)) {
        *Out++ = ' ';
      }
      Byte   = Bytes[Offset + Index];
      *Out++ = Hex[Byte >> 4];
      *Out++ = Hex[Byte & 0xFU];
    }
    *Out = '\0';
    ExcPrint ("+%02x: %a\n", (UINT32)Offset, Line);
  }
  return TRUE;
}

STATIC
BOOLEAN
TrialUint64Readable (
  IN UINT64  Address
  )
{
  CONST ARM_MEMORY_REGION_DESCRIPTOR_EX  *Region;

  if ((Address == 0) || ((Address & (sizeof (UINT64) - 1U)) != 0)) {
    return FALSE;
  }

  // The aligned load fits in one page. Limit it to platform RAM before
  // checking the translation and memory attributes.
  for (Region = GetPlatformMemoryMap (); (Region != NULL) && (Region->Length != 0); Region++) {
    if ((Region->HobOption != NoHob) &&
        (Region->ResourceType == EFI_RESOURCE_SYSTEM_MEMORY) &&
        ((Region->ArmAttributes == WRITE_BACK) || (Region->ArmAttributes == WRITE_BACK_XN)) &&
        (Region->Length >= sizeof (UINT64)) && (Address >= Region->Address) &&
        (Address - Region->Address <= Region->Length - sizeof (UINT64))) {
      return TrialStackPageReadable (Address);
    }
  }

  return FALSE;
}

STATIC
VOID
ReportTrialStack (
  IN CONST EFI_SYSTEM_CONTEXT_AARCH64  *Regs,
  IN UINT64                            CurrentEl,
  IN BOOLEAN                           HobsCached
  )
{
  CONST CHAR8  *Header;
  BOOLEAN      OldStack;
  UINT64       Value;

  Header   = NULL;
  OldStack = FALSE;
  if (HobsCached && ((Regs->SP & 0xFU) == 0)) {
    if (TrialRangeContains (&mTrialDxeStack, Regs->SP, TRIAL_STACK_BYTES)) {
      Header = "STACK=%u DXE\n";
    } else if (TrialRangeContains (&mTrialOldStack, Regs->SP, TRIAL_STACK_BYTES)) {
      Header   = "STACK=%u OLD\n";
      OldStack = TRUE;
    }
  }
  if ((Header == NULL) || (CurrentEl != 4) || ((ArmReadSctlr () & BIT0) == 0) ||
      !ReportTrialStackWindow (Regs->SP, Header)) {
    ExcPrint ("STACK=UNAVAILABLE\n");
    return;
  }
  if (!OldStack) {
    return;
  }

  if (((Regs->X1 & 0xFU) != 0) ||
      (!TrialRangeContains (&mTrialOldStack, Regs->X1, TRIAL_STACK_BYTES) &&
       !TrialRangeContains (&mTrialDxeStack, Regs->X1, TRIAL_STACK_BYTES)) ||
      !ReportTrialStackWindow (Regs->X1, "STACK_X1=%u\n")) {
    ExcPrint ("STACK_X1=UNAVAILABLE\n");
  }

  if (TrialUint64Readable (Regs->X0)) {
    Value = *(CONST volatile UINT64 *)(UINTN)Regs->X0;
    ExcPrint ("X0_DEREF=%016lx X15=%016lx EQ=%u\n", Value, Regs->X15, (UINT32)(Value == Regs->X15));
  } else {
    ExcPrint ("X0_DEREF=UNAVAILABLE X15=%016lx EQ=UNAVAILABLE\n", Regs->X15);
  }
}

STATIC
VOID
ReportTrialException (
  IN CONST CHAR8                       *Name,
  IN CONST EFI_SYSTEM_CONTEXT_AARCH64  *Regs
  )
{
  UINT64  CurrentEl;
  UINT64  HandlerSp;
  UINT64  CtxElr;
  UINT64  Elr;
  UINT64  Esr;
  UINT64  Far;
  UINT64  Spsr;
  UINT64  Vbar;
  UINT64  Snapshot;
  UINTN   DispatchSlot;
  BOOLEAN HobsCached;

  // Capture live state before calling the printer. Use cached HOB scalars
  // so the exception path never walks the HOB list.
  __asm__ __volatile__ (
    "mrs %0, CurrentEL\n\tmov %1, sp"
    : "=r" (CurrentEl), "=r" (HandlerSp)
    );
  Elr  = 0;
  Far  = 0;
  Vbar = 0;
  if (CurrentEl == 4) {
    __asm__ __volatile__ (
      "mrs %0, elr_el1\n\tmrs %1, esr_el1\n\tmrs %2, far_el1\n\tmrs %3, spsr_el1\n\tmrs %4, vbar_el1"
      : "=r" (Elr), "=r" (Esr), "=r" (Far), "=r" (Spsr), "=r" (Vbar)
      );
  } else if (CurrentEl == 8) {
    __asm__ __volatile__ (
      "mrs %0, elr_el2\n\tmrs %1, esr_el2\n\tmrs %2, far_el2\n\tmrs %3, spsr_el2\n\tmrs %4, vbar_el2"
      : "=r" (Elr), "=r" (Esr), "=r" (Far), "=r" (Spsr), "=r" (Vbar)
      );
  } else {
    Esr = Regs->ESR;
  }

  Snapshot     = ArmGenericTimerGetSystemCount ();
  DispatchSlot = (UINTN)&gNp05jDxeTrialDispatchStep;
  HobsCached   = mTrialHobsCached;
  MemoryFence ();

  // Start at the top of the existing bottom-third window. NP05J allows
  // 200 columns and 21 lines there, including the blank row after the hold line.
#if defined(USE_SCREEN_FOR_SERIAL_OUTPUT) && (USE_SCREEN_FOR_SERIAL_OUTPUT == 1)
  ExcPrint ("\v");
#endif
  ExcPrint ("[DXE_TRIAL] SNAP=%016lx BEGIN %a EL%u\n", Snapshot, Name, (UINT32)(CurrentEl >> 2));
  if (HobsCached && (mTrialDxeCore.Base != 0)) {
    ExcPrint (
      "DXE_CORE=[%016lx,%016lx) VBAR=%016lx DISP_SLOT=%016lx STACK_HOB=[%016lx,%016lx)\n",
      mTrialDxeCore.Base, mTrialDxeCore.End, Vbar, (UINT64)DispatchSlot, mTrialDxeStack.Base, mTrialDxeStack.End
      );
  } else {
    ExcPrint ("DXE_CORE=UNAVAILABLE VBAR=%016lx DISP_SLOT=%016lx\n", Vbar, (UINT64)DispatchSlot);
  }
  if ((CurrentEl == 4) || (CurrentEl == 8)) {
    ExcPrint ("HW  ELR=%016lx ESR=%08lx FAR=%016lx SPSR=%08lx\n", Elr, Esr, Far, Spsr);
  }
  CtxElr = Regs->ELR;
  ExcPrint ("CTX ELR=%016lx ESR=%08lx FAR=%016lx SPSR=%08lx\n", CtxElr, Regs->ESR, Regs->FAR, Regs->SPSR);
  ExcPrint ("CTX SP=%016lx HANDLER SP=%016lx LR=%016lx\n", Regs->SP, HandlerSp, Regs->LR);
  if ((CurrentEl == 4) && HobsCached &&
      TrialRangeContains (&mTrialDxeCore, DispatchSlot, sizeof (gNp05jDxeTrialDispatchStep))) {
    ReportTrialLastDispatch ();
    ReportTrialLastImage ();
  } else {
    // ArmCpuDxe's local zero is not evidence about the Core dispatcher.
    ExcPrint ("[DXE_TRIAL] DISP_LAST=UNAVAILABLE\n");
  }

  ExcPrint (
    "X0=%016lx X1=%016lx X2=%016lx X3=%016lx X4=%016lx X5=%016lx X6=%016lx X7=%016lx\n",
    Regs->X0, Regs->X1, Regs->X2, Regs->X3, Regs->X4, Regs->X5, Regs->X6, Regs->X7
    );
  ExcPrint (
    "X8=%016lx X9=%016lx X10=%016lx X11=%016lx X12=%016lx X13=%016lx X14=%016lx X15=%016lx\n",
    Regs->X8, Regs->X9, Regs->X10, Regs->X11, Regs->X12, Regs->X13, Regs->X14, Regs->X15
    );
  ExcPrint (
    "X16=%016lx X17=%016lx X18=%016lx X19=%016lx X20=%016lx X21=%016lx X22=%016lx X23=%016lx\n",
    Regs->X16, Regs->X17, Regs->X18, Regs->X19, Regs->X20, Regs->X21, Regs->X22, Regs->X23
    );
  ExcPrint (
    "X24=%016lx X25=%016lx X26=%016lx X27=%016lx X28=%016lx X29=%016lx X30=%016lx\n",
    Regs->X24, Regs->X25, Regs->X26, Regs->X27, Regs->X28, Regs->FP, Regs->LR
    );
  ReportTrialStack (Regs, CurrentEl, HobsCached);
  DescribeExceptionSyndrome (Esr);
  if (CurrentEl == 4) {
    ExcPrint (
      "FAULT CTX_ELR=%016lx ELR_EL1=%016lx FAR_EL1=%016lx ",
      CtxElr, Elr, Far
      );
  }
  ExcPrint ("[DXE_TRIAL] SNAP=%016lx END\n", Snapshot);
}
#endif

RETURN_STATUS
EFIAPI
DefaultExceptionHandlerLibConstructor (
  VOID
  )
{
#ifdef PABL_NP05J_DXE_TRIAL
  CacheTrialBootInfo ();
#endif
  return RETURN_SUCCESS;
}

STATIC
VOID
HoldBeforeWarmReset (
  IN UINT32  Seconds
  )
{
  UINTN   Freq;
  UINT64  StartCount;
  UINT64  TargetTicks;

  Freq = ArmGenericTimerGetTimerFreq ();
  if (Freq == 0) {
    volatile UINTN Spin;
    for (Spin = 0; Spin < (UINTN)Seconds * 50000000ULL; Spin++) {
    }
    return;
  }

  StartCount  = ArmGenericTimerGetSystemCount ();
  TargetTicks = (UINT64)Freq * (UINT64)Seconds;
  while ((ArmGenericTimerGetSystemCount () - StartCount) < TargetTicks) {
  }
}

STATIC
VOID
TriggerControlledReset (
  VOID
  )
{
  if (gRT != NULL && gRT->ResetSystem != NULL) {
    gRT->ResetSystem (EfiResetWarm, EFI_SUCCESS, 0, NULL);
    gRT->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL);
  }
  ResetWarm ();
  ResetCold ();
  CpuDeadLoop ();
}

/**
  This is the default action to take on an unexpected exception.

  Since this is exception context, avoid allocations, ConOut GOP calls, and
  unvalidated pointer dereferences.

  @param  ExceptionType    Type of the exception
  @param  SystemContext    Register state at the time of the Exception

**/
VOID
DefaultExceptionHandler (
  IN     EFI_EXCEPTION_TYPE  ExceptionType,
  IN OUT EFI_SYSTEM_CONTEXT  SystemContext
  )
{
  EFI_SYSTEM_CONTEXT_AARCH64  *Regs;
  UINT32                      Depth;
  CONST CHAR8                 *ExcName;
#ifndef PABL_NP05J_DXE_TRIAL
  CHAR8                       *Pdb;
  UINTN                       ImageBase;
  UINTN                       PeCoffSizeOfHeader;
  UINT64                      FpAddr;
  UINT64                      Elr;
  UINT64                      StackPointer;
  UINTN                       FrameIdx;
  INT32                       Offset;
#endif

  ArmDisableInterrupts ();
  ArmDisableAsynchronousAbort ();

  Depth = ++mExceptionDepth;
  MemoryFence ();

  Regs = SystemContext.SystemContextAArch64;
  if (Depth > 1U) {
    if (Depth == 2U) {
      ExcPrint (
        "\n[EXC] Recursive exception suppressed (ELR=0x%016lx ESR=0x%08lx FAR=0x%016lx)\n",
        (Regs != NULL) ? Regs->ELR : 0ULL,
        (Regs != NULL) ? Regs->ESR : 0ULL,
        (Regs != NULL) ? Regs->FAR : 0ULL
        );
      TriggerControlledReset ();
    }
    CpuDeadLoop ();
  }

  if (Regs == NULL) {
    ExcPrint ("\n[EXC] Null SystemContext\n");
    TriggerControlledReset ();
  }

  ExcName = ((UINTN)ExceptionType < ARRAY_SIZE (gExceptionTypeString))
            ? gExceptionTypeString[ExceptionType]
            : "Unknown";

#ifdef PABL_NP05J_DXE_TRIAL
  ReportTrialException (ExcName, Regs);
#else
  Elr          = Regs->ELR;
  StackPointer = Regs->SP;
  ExcPrint ("\n\n%a Exception at 0x%016lx\n", ExcName, Elr);

  Pdb = (Elr != 0) ? GetImageName ((UINTN)Elr, &ImageBase, &PeCoffSizeOfHeader) : NULL;
  if (Pdb != NULL) {
    ExcPrint (
      "PC 0x%012lx (0x%012lx+0x%08x) [ 0] %a\n",
      Elr,
      (UINT64)ImageBase,
      (UINT32)(Elr - ImageBase),
      BaseName (Pdb)
      );
  } else {
    ExcPrint ("PC 0x%012lx\n", Elr);
  }

  ExcPrint (
    "SP 0x%016lx  FP 0x%016lx  LR 0x%016lx\n",
    StackPointer,
    Regs->FP,
    Regs->LR
    );
  ExcPrint (
    "ELR 0x%016lx  SPSR 0x%08lx  ESR 0x%08lx  FAR 0x%016lx\n",
    Elr,
    Regs->SPSR,
    Regs->ESR,
    Regs->FAR
    );
  ExcPrint (
    "ESR : EC 0x%02x  IL 0x%x  ISS 0x%08x\n",
    (UINT32)((Regs->ESR & 0xFC000000ULL) >> 26),
    (UINT32)((Regs->ESR >> 25) & 0x1ULL),
    (UINT32)(Regs->ESR & 0x01FFFFFFULL)
    );
  DescribeExceptionSyndrome (Regs->ESR);

  ExcPrint ("\nRegisters:\n");
  ExcPrint ("  X0 0x%016lx   X1 0x%016lx\n", Regs->X0, Regs->X1);
  ExcPrint ("  X2 0x%016lx   X3 0x%016lx\n", Regs->X2, Regs->X3);
  ExcPrint ("  X4 0x%016lx   X5 0x%016lx\n", Regs->X4, Regs->X5);
  ExcPrint ("  X6 0x%016lx   X7 0x%016lx\n", Regs->X6, Regs->X7);
  ExcPrint ("  X8 0x%016lx   X9 0x%016lx\n", Regs->X8, Regs->X9);
  ExcPrint (" X10 0x%016lx  X11 0x%016lx\n", Regs->X10, Regs->X11);
  ExcPrint (" X12 0x%016lx  X13 0x%016lx\n", Regs->X12, Regs->X13);
  ExcPrint (" X14 0x%016lx  X15 0x%016lx\n", Regs->X14, Regs->X15);
  ExcPrint (" X16 0x%016lx  X17 0x%016lx\n", Regs->X16, Regs->X17);
  ExcPrint (" X18 0x%016lx  X19 0x%016lx\n", Regs->X18, Regs->X19);
  ExcPrint (" X20 0x%016lx  X21 0x%016lx\n", Regs->X20, Regs->X21);
  ExcPrint (" X22 0x%016lx  X23 0x%016lx\n", Regs->X22, Regs->X23);
  ExcPrint (" X24 0x%016lx  X25 0x%016lx\n", Regs->X24, Regs->X25);
  ExcPrint (" X26 0x%016lx  X27 0x%016lx\n", Regs->X26, Regs->X27);
  ExcPrint (" X28 0x%016lx  X29 0x%016lx\n", Regs->X28, Regs->FP);

  ExcPrint ("\nBacktrace:\n");
  FpAddr = Regs->FP;
  for (FrameIdx = 1; FrameIdx <= MAX_BACKTRACE_FRAMES; FrameIdx++) {
    UINT64  NextFp;
    UINT64  RetLr;

    if (!IsSafeRamPointer (FpAddr, 16ULL)) {
      break;
    }

    NextFp = ((CONST UINT64 *)(UINTN)FpAddr)[0];
    RetLr  = ((CONST UINT64 *)(UINTN)FpAddr)[1];
    Pdb    = GetImageName ((UINTN)RetLr, &ImageBase, &PeCoffSizeOfHeader);
    if (Pdb != NULL) {
      ExcPrint (
        " [%2d] PC 0x%012lx (0x%012lx+0x%08x) %a\n",
        (UINT32)FrameIdx,
        RetLr,
        (UINT64)ImageBase,
        (UINT32)(RetLr - ImageBase),
        BaseName (Pdb)
        );
    } else {
      ExcPrint (" [%2d] PC 0x%012lx\n", (UINT32)FrameIdx, RetLr);
    }

    if (NextFp <= FpAddr || (NextFp - FpAddr) >= 0x100000ULL) {
      break;
    }
    FpAddr = NextFp;
  }

  ExcPrint ("\nStack dump:\n");
  for (Offset = -64; Offset < 192; Offset += 32) {
    UINT64  Addr = StackPointer + (UINT64)(INT64)Offset;
    if (!IsSafeRamPointer (Addr, 32ULL)) {
      continue;
    }
    ExcPrint (
      "%c %013lx: %016lx %016lx %016lx %016lx\n",
      (Offset == 0) ? '>' : ' ',
      Addr,
      ((CONST UINT64 *)(UINTN)Addr)[0],
      ((CONST UINT64 *)(UINTN)Addr)[1],
      ((CONST UINT64 *)(UINTN)Addr)[2],
      ((CONST UINT64 *)(UINTN)Addr)[3]
      );
  }
#endif

#ifdef PABL_NP05J_DXE_TRIAL
  ExcPrint ("[EXC] Holding %us before warm reset...\n", EXC_RESET_HOLD_SECONDS);
#else
  {
    ARM_MEMORY_REGION_DESCRIPTOR_EX  *MemMap = GetPlatformMemoryMap ();
    EFI_PHYSICAL_ADDRESS             LiveRingAddr = 0;
    if (MemMap != NULL) {
      while (MemMap->Length != 0) {
        if (AsciiStrCmp (MemMap->Name, "Kernel Log") == 0 &&
            MemMap->Length >= 0x120000ULL) {
          LiveRingAddr = MemMap->Address + 0x100000ULL;
          break;
        }
        MemMap++;
      }
    }
    if (LiveRingAddr != 0) {
      ExcPrint ("\n[EXC] Holding %us before warm reset (LIVE_RING preserved at 0x%llx)...\n",
                EXC_RESET_HOLD_SECONDS, (UINT64)LiveRingAddr);
    } else {
      ExcPrint ("\n[EXC] Holding %us before warm reset...\n", EXC_RESET_HOLD_SECONDS);
    }
  }
#endif
  HoldBeforeWarmReset (EXC_RESET_HOLD_SECONDS);

  TriggerControlledReset ();
}
