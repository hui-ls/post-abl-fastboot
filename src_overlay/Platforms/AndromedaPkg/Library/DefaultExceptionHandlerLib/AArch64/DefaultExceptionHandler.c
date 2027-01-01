/** @file
  Hardened AArch64 default exception handler with recursion guard, safe RAM
  validation, bounded backtrace/stack dump, and automatic warm reset.

  Copyright (c) 2008 - 2010, Apple Inc. All rights reserved.<BR>
  Copyright (c) 2011 - 2014, ARM Ltd. All rights reserved.<BR>

  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Uefi.h>
#ifdef PABL_NP05J_DXE_TRIAL
#include <PiDxe.h>
#include <Guid/MemoryAllocationHob.h>
#include <IndustryStandard/PeImage.h>
#include <Library/BaseMemoryLib.h>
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

#ifdef PABL_NP05J_DXE_TRIAL
#define EXC_RESET_HOLD_SECONDS  30U  // A hardware watchdog may reset sooner.
#else
#define EXC_RESET_HOLD_SECONDS  5U
#endif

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
#define TRIAL_PAGE_SIZE                 0x1000ULL
#define TRIAL_PAR_PAGE_MASK             0x0000FFFFFFFFF000ULL
#define TRIAL_HOB_MAX_BYTES             0x10000ULL
#define TRIAL_STACK_LOOKBACK            0x200ULL
#define TRIAL_STACK_MAX_SCAN            0x40000ULL  // Size of the NP05J PrePi and DXE stack reservations.
#define TRIAL_STACK_WORDS_PER_LINE      4U
#define TRIAL_STACK_MAX_WORDS          (6U * TRIAL_STACK_WORDS_PER_LINE)
#define TRIAL_DXE_STACK_BASE            0xC3BC0000ULL
#define TRIAL_DXE_STACK_END             0xC3C00000ULL
#define TRIAL_DXE_STACK_PAIRS_PER_LINE  8U

STATIC_ASSERT (
  ((TRIAL_DXE_STACK_BASE | TRIAL_DXE_STACK_END) & (TRIAL_PAGE_SIZE - 1)) == 0 &&
  TRIAL_DXE_STACK_BASE < TRIAL_DXE_STACK_END && TRIAL_DXE_STACK_END <= MAX_UINT32,
  "DXE stack scan requires page-aligned, 32-bit bounds"
  );

// FFS file name of DxeCore in the inner FV, as copied into the module HOB.
STATIC CONST EFI_GUID  mTrialDxeCoreFileGuid = {
  0xd6a2cb7f, 0x6a18, 0x4e2f, { 0xb4, 0x3b, 0x99, 0x20, 0xa7, 0x33, 0x70, 0x0a }
};

STATIC
UINT64
ReportTrialTranslation (
  IN CONST CHAR8  *Region OPTIONAL,
  IN UINT64       Address,
  IN BOOLEAN      WriteAccess
  )
{
  UINT64  SavedPar;
  UINT64  Par;
  UINT64  Ttbr0;

  // Probe the active EL1 data translation without dereferencing the VA.
  // PAR_EL1 is also used by firmware outside the exception reporter.
  __asm__ __volatile__ ("mrs %0, par_el1" : "=r" (SavedPar));
  if (WriteAccess) {
    __asm__ __volatile__ ("mrs %0, ttbr0_el1\n\tat s1e1w, %1" : "=&r" (Ttbr0) : "r" (Address) : "memory");
  } else {
    __asm__ __volatile__ ("mrs %0, ttbr0_el1\n\tat s1e1r, %1" : "=&r" (Ttbr0) : "r" (Address) : "memory");
  }
  __asm__ __volatile__ (
    "isb\n\tmrs %0, par_el1\n\tmsr par_el1, %1"
    : "=&r" (Par) : "r" (SavedPar) : "memory"
    );

  if (Region != NULL) {
    ExcPrint (
      "AT %a %a VA=%016lx PAR_EL1=%016lx TTBR0_EL1=%016lx\n",
      Region, WriteAccess ? "W" : "R", Address, Par, Ttbr0
      );
  }
  return Par;
}

STATIC
BOOLEAN
TrialIdentityReadPage (
  IN CONST CHAR8  *Region OPTIONAL,
  IN UINT64       Address
  )
{
  UINT64  Par;

  Par = ReportTrialTranslation (Region, Address, FALSE);
  return (Par & (TRIAL_PAR_PAGE_MASK | BIT0)) == (Address & TRIAL_PAR_PAGE_MASK);
}

STATIC
VOID
DumpTrialStack (
  IN UINT64                           Sp,
  IN CONST EFI_HOB_MEMORY_ALLOCATION  *Allocation OPTIONAL
  )
{
  CONST ARM_MEMORY_REGION_DESCRIPTOR_EX  *Ram;
  UINT64                                 RamTop;
  UINT64                                 StackBase;
  UINT64                                 StackTop;
  UINT64                                 DumpBase;
  UINT64                                 DumpEnd;
  UINT64                                 Address;
  UINT64                                 Word;
  UINT32                                 NonZero;
  UINT32                                 SkippedPages;
  UINTN                                  LineLength;
  CHAR8                                  Line[TRIAL_STACK_WORDS_PER_LINE * 34U];

  // An allocation HOB alone does not guarantee that the range is RAM.
  // In the fallback case SP may be just above the last byte of the stack.
  for (Ram = GetPlatformMemoryMap (); (Ram != NULL) && (Ram->Length != 0); Ram++) {
    if ((Ram->HobOption != NoHob) && (Ram->ResourceType == EFI_RESOURCE_SYSTEM_MEMORY) &&
        ((Ram->ArmAttributes == WRITE_BACK_XN) || (Ram->ArmAttributes == WRITE_BACK) ||
         (Ram->ArmAttributes == WRITE_THROUGH_XN) || (Ram->ArmAttributes == WRITE_THROUGH)) &&
        (Sp >= Ram->Address) &&
        ((Sp - Ram->Address < Ram->Length) || ((Allocation == NULL) && (Sp - Ram->Address == Ram->Length)))) {
      break;
    }
  }
  if ((Ram == NULL) || (Ram->Length == 0) || (Ram->Length > MAX_UINT64 - Ram->Address)) {
    ExcPrint ("CTX SP dump skipped: no cacheable RAM bound\n");
    return;
  }

  RamTop    = Ram->Address + Ram->Length;
  StackBase = Ram->Address;
  if (Allocation != NULL) {
    StackBase = MAX (StackBase, Allocation->AllocDescriptor.MemoryBaseAddress);
    StackTop  = Allocation->AllocDescriptor.MemoryBaseAddress + Allocation->AllocDescriptor.MemoryLength;
    ExcPrint ("CTX SP stack_top=%016lx (allocation HOB @%016lx)\n", StackTop, (UINT64)(UINTN)Allocation);
  } else {
    BOOLEAN  UefiStack;

    UefiStack = (AsciiStrCmp (Ram->Name, "UEFI Stack") == 0);
    StackTop  = UefiStack ? RamTop : Sp;
    ExcPrint (
      "CTX SP dump fallback: no usable allocation HOB; stack_top=%016lx (%a)\n",
      StackTop, UefiStack ? "static UEFI Stack" : "CTX SP, below SP only"
      );
  }

  DumpBase = MAX ((Sp >= TRIAL_STACK_LOOKBACK) ? Sp - TRIAL_STACK_LOOKBACK : 0, StackBase);
  DumpEnd  = MIN (StackTop, RamTop) & ~(sizeof (UINT64) - 1ULL);
  if ((DumpBase >= DumpEnd) || (ALIGN_VALUE (DumpBase, sizeof (UINT64)) >= DumpEnd)) {
    ExcPrint ("CTX SP dump skipped: no complete qwords in bounded range\n");
    return;
  }

  DumpBase = ALIGN_VALUE (DumpBase, sizeof (UINT64));
  if (DumpEnd - DumpBase > TRIAL_STACK_MAX_SCAN) {
    DumpEnd = DumpBase + TRIAL_STACK_MAX_SCAN;
    ExcPrint ("CTX SP dump scan capped at %u bytes\n", (UINT32)TRIAL_STACK_MAX_SCAN);
  }
  ExcPrint ("CTX SP dump [%016lx,%016lx)\n", DumpBase, DumpEnd);

  LineLength   = 0;
  NonZero      = 0;
  SkippedPages = 0;
  for (Address = DumpBase; Address < DumpEnd; Address += sizeof (UINT64)) {
    if (((Address == DumpBase) || ((Address & (TRIAL_PAGE_SIZE - 1)) == 0)) &&
        !TrialIdentityReadPage (NULL, Address)) {
      SkippedPages++;
      Address = (Address & ~(TRIAL_PAGE_SIZE - 1)) + TRIAL_PAGE_SIZE - sizeof (UINT64);
      continue;
    }

    Word = *(CONST volatile UINT64 *)(UINTN)Address;
    if (Word == 0) {
      continue;
    }
    NonZero++;
    if (NonZero > TRIAL_STACK_MAX_WORDS) {
      continue;
    }

    LineLength += AsciiSPrint (
                    Line + LineLength, sizeof (Line) - LineLength, "%a%016lx:%016lx",
                    (LineLength == 0) ? "" : " ", Address, Word
                    );
    if ((NonZero % TRIAL_STACK_WORDS_PER_LINE) == 0) {
      ExcPrint ("%a\n", Line);
      LineLength = 0;
    }
  }
  if (LineLength != 0) {
    ExcPrint ("%a\n", Line);
  }

  ExcPrint (
    "CTX SP dump: %u nonzero, %u shown, %u pages without identity reads\n",
    NonZero, MIN (NonZero, TRIAL_STACK_MAX_WORDS), SkippedPages
    );
}

STATIC
UINT64
ReadTrialDxeImageSize (
  IN UINT64  ImageBase,
  IN UINT64  AllocationSize,
  IN UINT64  Entry
  )
{
  CONST EFI_IMAGE_DOS_HEADER    *Dos;
  CONST EFI_IMAGE_NT_HEADERS64  *Pe;
  UINT32                        PeOffset;
  UINT64                        ImageSize;
  UINT32                        EntryRva;

  // The module HOB size is page-rounded. Read the exact size from the
  // relocated PE32+ header, confined to its probed first page.
  if (((ImageBase & (TRIAL_PAGE_SIZE - 1)) != 0) || (AllocationSize < TRIAL_PAGE_SIZE) ||
      !TrialIdentityReadPage (NULL, ImageBase)) {
    return 0;
  }

  Dos      = (CONST EFI_IMAGE_DOS_HEADER *)(UINTN)ImageBase;
  PeOffset = Dos->e_lfanew;
  if ((Dos->e_magic != EFI_IMAGE_DOS_SIGNATURE) || ((PeOffset & 7U) != 0) ||
      (PeOffset < sizeof (*Dos)) || (PeOffset > TRIAL_PAGE_SIZE - sizeof (*Pe))) {
    return 0;
  }

  Pe = (CONST EFI_IMAGE_NT_HEADERS64 *)(UINTN)(ImageBase + PeOffset);
  if ((Pe->Signature != EFI_IMAGE_NT_SIGNATURE) ||
      (Pe->FileHeader.Machine != EFI_IMAGE_MACHINE_AARCH64) ||
      (Pe->FileHeader.SizeOfOptionalHeader < sizeof (Pe->OptionalHeader)) ||
      (Pe->OptionalHeader.Magic != EFI_IMAGE_NT_OPTIONAL_HDR64_MAGIC)) {
    return 0;
  }

  ImageSize = Pe->OptionalHeader.SizeOfImage;
  EntryRva  = Pe->OptionalHeader.AddressOfEntryPoint;
  if ((ImageSize < sizeof (UINT32)) || (EFI_PAGES_TO_SIZE (EFI_SIZE_TO_PAGES (ImageSize)) != AllocationSize) ||
      (EntryRva == 0) || ((EntryRva & 3U) != 0) || (EntryRva > ImageSize - sizeof (UINT32)) ||
      (ImageBase + EntryRva != Entry)) {
    return 0;
  }

  return ImageSize;
}

STATIC
VOID
ScanTrialDxeStack (
  IN CONST ARM_MEMORY_REGION_DESCRIPTOR_EX   *Heap,
  IN CONST EFI_HOB_MEMORY_ALLOCATION_MODULE  *Module OPTIONAL
  )
{
  UINT64  ImageBase;
  UINT64  AllocationSize;
  UINT64  ImageSize;
  UINT64  ImageEnd;
  UINT64  Page;
  UINT64  Address;
  UINT64  Word;
  UINT32  Matches;
  UINT32  SkippedPages;
  UINTN   LineLength;
  CHAR8   Line[TRIAL_DXE_STACK_PAIRS_PER_LINE * 19U]; // Eight hex digits, ":+", eight digits, separator.

  if (Module == NULL) {
    ExcPrint ("DXE stack scan skipped: no unique DxeCore module HOB\n");
    return;
  }

  if ((Heap == NULL) || (Heap->HobOption == NoHob) || (Heap->ResourceType != EFI_RESOURCE_SYSTEM_MEMORY) ||
      (Heap->ArmAttributes != WRITE_BACK_XN) || (TRIAL_DXE_STACK_BASE < Heap->Address) ||
      (TRIAL_DXE_STACK_END - Heap->Address > Heap->Length)) {
    ExcPrint ("DXE stack scan skipped: reservation outside trial RAM\n");
    return;
  }

  ImageBase      = Module->MemoryAllocationHeader.MemoryBaseAddress;
  AllocationSize = Module->MemoryAllocationHeader.MemoryLength;
  if ((ImageBase < Heap->Address) || (ImageBase >= TRIAL_DXE_STACK_BASE) ||
      (AllocationSize > TRIAL_DXE_STACK_BASE - ImageBase)) {
    ExcPrint ("DXE stack scan skipped: DxeCore allocation outside heap below stack\n");
    return;
  }

  ImageSize = ReadTrialDxeImageSize (ImageBase, AllocationSize, Module->EntryPoint);
  if (ImageSize == 0) {
    ExcPrint ("DXE stack scan skipped: unreadable or inconsistent DxeCore PE header\n");
    return;
  }

  ImageEnd = ImageBase + ImageSize;
  ExcPrint (
    "DXE stack [%08x,%08x) DxeCore [%08x,%08x)\n",
    (UINT32)TRIAL_DXE_STACK_BASE, (UINT32)TRIAL_DXE_STACK_END, (UINT32)ImageBase, (UINT32)ImageEnd
    );
  Matches      = 0;
  SkippedPages = 0;
  LineLength   = 0;
  // A matching qword is only an address candidate; this does not unwind frames.
  for (Page = TRIAL_DXE_STACK_BASE; Page < TRIAL_DXE_STACK_END; Page += TRIAL_PAGE_SIZE) {
    if (!TrialIdentityReadPage (NULL, Page)) {
      SkippedPages++;
      continue;
    }

    for (Address = Page; Address < Page + TRIAL_PAGE_SIZE; Address += sizeof (UINT64)) {
      Word = *(CONST volatile UINT64 *)(UINTN)Address;
      if ((Word < ImageBase) || (Word >= ImageEnd)) {
        continue;
      }
      Matches++;
      if (Matches > TRIAL_STACK_MAX_WORDS) {
        continue;
      }

      LineLength += AsciiSPrint (
                      Line + LineLength, sizeof (Line) - LineLength, "%a%08x:+%08x",
                      (LineLength == 0) ? "" : " ", (UINT32)Address, (UINT32)(Word - ImageBase)
                      );
      if ((Matches % TRIAL_DXE_STACK_PAIRS_PER_LINE) == 0) {
        ExcPrint ("%a\n", Line);
        LineLength = 0;
      }
    }
  }
  if (LineLength != 0) {
    ExcPrint ("%a\n", Line);
  }
  ExcPrint (
    "DXE stack: %u matches, %u shown, %u pages skipped (no identity read)\n",
    Matches, MIN (Matches, TRIAL_STACK_MAX_WORDS), SkippedPages
    );
}

STATIC
CONST EFI_HOB_MEMORY_ALLOCATION *
ReportTrialHandoffHobs (
  IN  CONST ARM_MEMORY_REGION_DESCRIPTOR_EX   *Heap,
  IN  CONST UINT64                            *SpPa OPTIONAL,
  OUT CONST EFI_HOB_MEMORY_ALLOCATION_MODULE  **DxeCoreModule
  )
{
  CONST EFI_HOB_HANDOFF_INFO_TABLE        *Phit;
  CONST EFI_HOB_GENERIC_HEADER            *Header;
  CONST EFI_HOB_RESOURCE_DESCRIPTOR       *Resource;
  CONST EFI_HOB_MEMORY_ALLOCATION         *Allocation;
  CONST EFI_HOB_MEMORY_ALLOCATION         *StackAllocation;
  CONST EFI_HOB_MEMORY_ALLOCATION_MODULE  *Module;
  UINT64                                  Base;
  UINT64                                  Last;
  UINT64                                  Cursor;
  UINT16                                  Length;
  UINT32                                  ResourceMatches;
  UINT32                                  AllocationMatches;
  UINT32                                  DxeCoreMatches;

  // PrePi constructs its handoff list at the base of DXE Heap. Use that
  // list directly: the exception can occur before DXE tables are available.
  *DxeCoreModule = NULL;
  if ((Heap == NULL) || (Heap->Length < sizeof (*Phit) + sizeof (*Header))) {
    ExcPrint ("Handoff HOBs skipped: DXE Heap not found\n");
    return NULL;
  }

  Base = Heap->Address;
  if (((Base & (TRIAL_PAGE_SIZE - 1)) != 0) || !TrialIdentityReadPage ("handoff PHIT", Base)) {
    ExcPrint ("Handoff HOBs skipped: unreadable PHIT at %016lx\n", Base);
    return NULL;
  }

  Phit = (CONST EFI_HOB_HANDOFF_INFO_TABLE *)(UINTN)Base;
  Last = Phit->EfiEndOfHobList;
  if ((Phit->Header.HobType != EFI_HOB_TYPE_HANDOFF) || (Phit->Header.HobLength != sizeof (*Phit)) ||
      (Phit->EfiMemoryBottom != Base) || ((Last & 7U) != 0) || (Last < Base + sizeof (*Phit)) ||
      (Last - Base > MIN (Heap->Length, TRIAL_HOB_MAX_BYTES) - sizeof (*Header)) ||
      (Phit->EfiFreeMemoryBottom < Last + sizeof (*Header))) {
    ExcPrint ("Handoff HOBs skipped: invalid PHIT bounds (base=%016lx end=%016lx)\n", Base, Last);
    return NULL;
  }

  for (Cursor = Base + TRIAL_PAGE_SIZE; Cursor <= Last; Cursor += TRIAL_PAGE_SIZE) {
    if (!TrialIdentityReadPage (NULL, Cursor)) {
      ExcPrint ("Handoff HOBs skipped: unreadable page at %016lx\n", Cursor);
      return NULL;
    }
  }

  Header = (CONST EFI_HOB_GENERIC_HEADER *)(UINTN)Last;
  if ((Header->HobType != EFI_HOB_TYPE_END_OF_HOB_LIST) || (Header->HobLength != sizeof (*Header))) {
    ExcPrint ("Handoff HOBs skipped: invalid terminator at %016lx\n", Last);
    return NULL;
  }

  ResourceMatches   = 0;
  AllocationMatches = 0;
  StackAllocation   = NULL;
  Module            = NULL;
  DxeCoreMatches    = 0;
  for (Cursor = Base + sizeof (*Phit); Cursor < Last; Cursor += Length) {
    Header = (CONST EFI_HOB_GENERIC_HEADER *)(UINTN)Cursor;
    Length = Header->HobLength;
    if ((Length < sizeof (*Header)) || ((Length & 7U) != 0) || (Length > Last - Cursor) ||
        (Header->HobType == EFI_HOB_TYPE_END_OF_HOB_LIST) ||
        ((Header->HobType == EFI_HOB_TYPE_RESOURCE_DESCRIPTOR) && (Length < sizeof (*Resource))) ||
        ((Header->HobType == EFI_HOB_TYPE_MEMORY_ALLOCATION) && (Length < sizeof (*Allocation)))) {
      ExcPrint ("Handoff HOB scan stopped: invalid HOB at %016lx\n", Cursor);
      return NULL;
    }

    if (Header->HobType == EFI_HOB_TYPE_RESOURCE_DESCRIPTOR) {
      Resource = (CONST EFI_HOB_RESOURCE_DESCRIPTOR *)Header;
      if ((SpPa != NULL) && (*SpPa >= Resource->PhysicalStart) &&
          (*SpPa - Resource->PhysicalStart < Resource->ResourceLength)) {
        ExcPrint (
          "SP resource HOB @%016lx type=%u attr=%016lx owner=%g\n  base=%016lx len=%016lx\n",
          Cursor, (UINT32)Resource->ResourceType, (UINT64)Resource->ResourceAttribute,
          &Resource->Owner, Resource->PhysicalStart, Resource->ResourceLength
          );
        ResourceMatches++;
      }
    } else if (Header->HobType == EFI_HOB_TYPE_MEMORY_ALLOCATION) {
      UINT64  AllocationBase;
      UINT64  AllocationLength;

      Allocation       = (CONST EFI_HOB_MEMORY_ALLOCATION *)Header;
      AllocationBase   = Allocation->AllocDescriptor.MemoryBaseAddress;
      AllocationLength = Allocation->AllocDescriptor.MemoryLength;
      if ((SpPa != NULL) && (*SpPa >= AllocationBase) && (*SpPa - AllocationBase < AllocationLength)) {
        ExcPrint (
          "SP allocation HOB @%016lx type=%u name=%g\n  base=%016lx len=%016lx\n",
          Cursor, (UINT32)Allocation->AllocDescriptor.MemoryType, &Allocation->AllocDescriptor.Name,
          AllocationBase, AllocationLength
          );
        AllocationMatches++;
        // If allocations overlap, use the most specific valid bound.
        if (AllocationLength > MAX_UINT64 - AllocationBase) {
          ExcPrint ("SP allocation HOB ignored: base + length overflows\n");
        } else if ((StackAllocation == NULL) || (AllocationLength < StackAllocation->AllocDescriptor.MemoryLength)) {
          StackAllocation = Allocation;
        }
      }

      if ((Length >= sizeof (*Module)) && CompareGuid (&Allocation->AllocDescriptor.Name, &gEfiHobMemoryAllocModuleGuid)) {
        CONST EFI_HOB_MEMORY_ALLOCATION_MODULE  *Candidate = (CONST EFI_HOB_MEMORY_ALLOCATION_MODULE *)Header;

        if (CompareGuid (&Candidate->ModuleName, &mTrialDxeCoreFileGuid)) {
          Module = Candidate;
          DxeCoreMatches++;
        }
      }
    }
  }

  if (SpPa != NULL) {
    ExcPrint (
      "Handoff PHIT=%016lx CTX SP PA=%016lx: resource=%u allocation=%u\n",
      Base, *SpPa, ResourceMatches, AllocationMatches
      );
  }
  if (DxeCoreMatches == 1) {
    *DxeCoreModule = Module;
  }
  return StackAllocation;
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
  UINT64  StackSelect;
  UINT64  LiveSpEl0;
  UINT64  Elr;
  UINT64  Spsr;
  UINT64  Esr;
  UINT64  Far;
  UINT64  Vbar;
  UINT64  Ttbr0;
  UINT64  Tcr;
  UINT64  Sctlr;
  UINT64  RootBase;
  UINT64  CtxSp;
  UINT64  InterruptedSp;
  UINT32  InterruptedMode;

  // Capture live C-handler state before logging. If SP_EL0 is selected,
  // the value from MOV SP is its live value; do not use MRS SP_EL0 then.
  __asm__ __volatile__ (
    "mrs %0, CurrentEL\n\tmov %1, sp\n\tmrs %2, SPSel"
    : "=r" (CurrentEl), "=r" (HandlerSp), "=r" (StackSelect)
    );
  LiveSpEl0 = HandlerSp;
  if (((CurrentEl == 4) || (CurrentEl == 8)) && (StackSelect != 0)) {
    __asm__ __volatile__ ("mrs %0, sp_el0" : "=r" (LiveSpEl0));
  }
  if (CurrentEl == 4) {
    __asm__ __volatile__ (
      "mrs %0, elr_el1\n\tmrs %1, spsr_el1\n\tmrs %2, esr_el1\n\tmrs %3, far_el1\n\t"
      "mrs %4, vbar_el1\n\tmrs %5, ttbr0_el1\n\tmrs %6, tcr_el1\n\tmrs %7, sctlr_el1"
      : "=r" (Elr), "=r" (Spsr), "=r" (Esr), "=r" (Far), "=r" (Vbar), "=r" (Ttbr0),
        "=r" (Tcr), "=r" (Sctlr)
      );
  } else if (CurrentEl == 8) {
    __asm__ __volatile__ (
      "mrs %0, elr_el2\n\tmrs %1, spsr_el2\n\tmrs %2, esr_el2\n\tmrs %3, far_el2\n\t"
      "mrs %4, vbar_el2\n\tmrs %5, ttbr0_el2\n\tmrs %6, tcr_el2\n\tmrs %7, sctlr_el2"
      : "=r" (Elr), "=r" (Spsr), "=r" (Esr), "=r" (Far), "=r" (Vbar), "=r" (Ttbr0),
        "=r" (Tcr), "=r" (Sctlr)
      );
  } else {
    ExcPrint ("[DXE_TRIAL] Unsupported exception level\n");
    return;
  }

  // Keep this path independent of DXE system tables and arbitrary stack
  // pointers: either can be unusable when the exception happens early.
  ExcPrint ("\n[DXE_TRIAL] %a EL%u\n", Name, (UINT32)(CurrentEl >> 2));
  ExcPrint ("HW  ELR=%016lx FAR=%016lx\n", Elr, Far);
  ExcPrint ("HW  ESR=%08lx SPSR=%08lx\n", Esr, Spsr);
  ExcPrint ("CTX ELR=%016lx FAR=%016lx\n", Regs->ELR, Regs->FAR);
  ExcPrint ("CTX ESR=%08lx SPSR=%08lx\n", Regs->ESR, Regs->SPSR);
  ExcPrint ("HW  VBAR=%016lx TTBR0=%016lx\n", Vbar, Ttbr0);
  ExcPrint ("HW  TCR=%016lx SCTLR=%016lx\n", Tcr, Sctlr);
  CtxSp = Regs->SP;
  ExcPrint ("CTX SP=%016lx align16=%a HANDLER SP=%016lx\n", CtxSp, ((CtxSp & 0xFU) == 0) ? "yes" : "no", HandlerSp);
  ExcPrint ("CTX FRAME=%016lx HANDLER SPSel=%u\n", (UINT64)(UINTN)Regs, (UINT32)StackSelect);
  // ArmExceptionLib saves the vector-entry SP_ELx, including on an
  // exception from SP_EL0. Only the ELxh case interrupted that bank.
  ExcPrint ("CTX SP slot @%016lx: vector SP_EL%u\n", (UINT64)(UINTN)&Regs->SP, (UINT32)(CurrentEl >> 2));
  ExcPrint (
    "SP sources: HANDLER=C live SP; SP_EL0(live,%a)=%016lx\n",
    (StackSelect == 0) ? "mov sp" : "mrs", LiveSpEl0
    );
  ExcPrint ("CTX LR=%016lx FP=%016lx\n", Regs->LR, Regs->FP);
  ExcPrint ("CTX X0=%016lx X1=%016lx (saved X1 slot @%016lx)\n", Regs->X0, Regs->X1, (UINT64)(UINTN)&Regs->X1);
  ExcPrint ("CTX X2=%016lx X3=%016lx\n", Regs->X2, Regs->X3);
  ExcPrint ("CTX X16=%016lx X17=%016lx\n", Regs->X16, Regs->X17);
  ExcPrint ("CTX X19=%016lx X20=%016lx\n", Regs->X19, Regs->X20);
  ExcPrint ("CTX X21=%016lx X22=%016lx\n", Regs->X21, Regs->X22);
  ExcPrint ("CTX X23=%016lx X24=%016lx\n", Regs->X23, Regs->X24);
  ExcPrint ("CTX X25=%016lx X26=%016lx\n", Regs->X25, Regs->X26);
  ExcPrint ("CTX X27=%016lx X28=%016lx\n", Regs->X27, Regs->X28);
  DescribeExceptionSyndrome (Esr);

  if ((CurrentEl != 4) || ((Sctlr & BIT0) == 0) || (((Esr >> 26) & 0x3fU) != 0x21U)) {
    return;
  }

  ReportTrialTranslation ("fault PC", Elr, FALSE);
  ReportTrialTranslation ("vectors", Vbar, FALSE);
  ReportTrialTranslation ("handler stack", HandlerSp, TRUE);
  ReportTrialTranslation ("exception frame", (UINTN)Regs, TRUE);
  InterruptedMode = (UINT32)(Spsr & 0x1FU);
  InterruptedSp   = 0;
  if (InterruptedMode == 5U) { // EL1h
    InterruptedSp = CtxSp;
  } else if ((InterruptedMode == 4U) && (StackSelect != 0)) { // EL1t, SP_EL0 bank is inactive in the handler
    InterruptedSp = LiveSpEl0;
  }

  if (InterruptedSp != 0) {
    ExcPrint (
      "Interrupted %a SP=%016lx align16=%a\n",
      (InterruptedMode == 5U) ? "SP_EL1" : "SP_EL0", InterruptedSp,
      ((InterruptedSp & 0xFU) == 0) ? "yes" : "no"
      );
    ReportTrialTranslation ("interrupted stack at SP", InterruptedSp, TRUE);
    if ((InterruptedSp & (TRIAL_PAGE_SIZE - 1)) == 0) {
      // The interrupted SP can be the first address above a descending stack.
      ReportTrialTranslation ("interrupted stack below SP", InterruptedSp - 16, TRUE);
    }
  } else {
    ExcPrint ("Interrupted SP unavailable (SPSR.M=%02x)\n", InterruptedMode);
  }

  if (((Tcr & (BIT59 | BIT15 | BIT14)) == 0) && (((Tcr >> 32) & 7U) <= 5U)) {
    CONST ARM_MEMORY_REGION_DESCRIPTOR_EX   *Heap;
    CONST EFI_HOB_MEMORY_ALLOCATION         *StackAllocation;
    CONST EFI_HOB_MEMORY_ALLOCATION_MODULE  *DxeCoreModule;
    UINT64                                  CtxSpPa;
    UINT64                                  Par;

    // In the 4 KiB, up-to-48-bit PA regime, remove the ASID and CnP.
    // This probes the root's numeric address as a VA; the walker uses its PA.
    RootBase = Ttbr0 & 0x0000FFFFFFFFFFFEULL;
    if ((RootBase >= TRIAL_DXE_STACK_BASE) && (RootBase < TRIAL_DXE_STACK_END)) {
      ExcPrint ("WARNING TTBR0 root PA=%016lx lies in the trial stack reservation\n", RootBase);
    }
    ReportTrialTranslation ("TTBR0 base as VA", RootBase, FALSE);

    Par     = (CtxSp != 0) ? ReportTrialTranslation ("CTX SP", CtxSp, FALSE) : BIT0;
    CtxSpPa = 0;
    if ((Par & BIT0) == 0) {
      // The HOB lists physical ranges; the dump requires identity-mapped RAM.
      CtxSpPa = (Par & TRIAL_PAR_PAGE_MASK) | (CtxSp & (TRIAL_PAGE_SIZE - 1));
      ExcPrint ("CTX SP PA=%016lx identity=%a\n", CtxSpPa, (CtxSpPa == CtxSp) ? "yes" : "no");
    } else if (CtxSp != 0) {
      ExcPrint ("CTX SP PA unavailable; SP HOB query skipped\n");
    } else {
      ExcPrint ("CTX SP is zero; SP HOB query and dump skipped\n");
    }

    Heap = GetPlatformMemoryMap ();
    while ((Heap != NULL) && (Heap->Length != 0) && (AsciiStrCmp (Heap->Name, "DXE Heap") != 0)) {
      Heap++;
    }
    StackAllocation = ReportTrialHandoffHobs (Heap, ((Par & BIT0) == 0) ? &CtxSpPa : NULL, &DxeCoreModule);
    if (CtxSp != 0) {
      if (((Par & BIT0) == 0) && (CtxSpPa != CtxSp)) {
        ExcPrint ("CTX SP dump skipped: non-identity SP translation\n");
      } else {
        DumpTrialStack (CtxSp, StackAllocation);
      }
    }
    ScanTrialDxeStack (Heap, DxeCoreModule);
  } else {
    ExcPrint ("CTX SP PA/HOB/dump and DXE stack scan skipped: unsupported EL1 translation regime\n");
  }
}
#endif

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
  HoldBeforeWarmReset (EXC_RESET_HOLD_SECONDS);

  TriggerControlledReset ();
}
