/** @file

  Copyright (c) 2011-2017, ARM Limited. All rights reserved.

  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <PiPei.h>

#include <Library/BaseLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugAgentLib.h>
#include <Library/PrePiLib.h>
#include <Library/PrintLib.h>
#include <Library/PrePiHobListPointerLib.h>
#include <Library/TimerLib.h>
#include <Library/PerformanceLib.h>

#include <Ppi/GuidedSectionExtraction.h>
#include <Ppi/ArmMpCoreInfo.h>
#include <Ppi/SecPerformance.h>

#include "PrePi.h"

#include <Library/MemoryMapHelperLib.h>
#include <Library/PablHwWdog.h>
#if defined(USE_SCREEN_FOR_SERIAL_OUTPUT) && (USE_SCREEN_FOR_SERIAL_OUTPUT == 1)
#include <Library/FrameBufferSerialPortLib.h>
#endif

////////////////////////////////////////////
// Patch: call lk scheduler related function.
#include <Library/ConfigurationMapHelperLib.h>
#include <Library/SecProtocolFinderLib.h>
////////////////////////////////////////////
#include <Guid/DxeMemoryProtectionSettings.h>
#include <Guid/MmMemoryProtectionSettings.h>

#define IS_XIP()  (((UINT64)FixedPcdGet64 (PcdFdBaseAddress) > mSystemMemoryEnd) ||\
                  ((FixedPcdGet64 (PcdFdBaseAddress) + FixedPcdGet32 (PcdFdSize)) <= FixedPcdGet64 (PcdSystemMemoryBase)))

UINT64  mSystemMemoryEnd = FixedPcdGet64 (PcdSystemMemoryBase) +
                           FixedPcdGet64 (PcdSystemMemorySize) - 1;

////////////////////////////////////////////
// Patch: call lk scheduler related function.
extern VOID _ModuleEntryPoint(VOID);
VOID PeiContinueBoot(VOID* ARGS);
VOID* PeiServiceTablePtr = NULL;
////////////////////////////////////////////
EFI_STATUS
GetPlatformPpi (
  IN  EFI_GUID  *PpiGuid,
  OUT VOID      **Ppi
  )
{
  UINTN                   PpiListSize;
  UINTN                   PpiListCount;
  EFI_PEI_PPI_DESCRIPTOR  *PpiList;
  UINTN                   Index;

  PpiListSize = 0;
  ArmPlatformGetPlatformPpiList (&PpiListSize, &PpiList);
  PpiListCount = PpiListSize / sizeof (EFI_PEI_PPI_DESCRIPTOR);
  for (Index = 0; Index < PpiListCount; Index++, PpiList++) {
    if (CompareGuid (PpiList->Guid, PpiGuid) == TRUE) {
      *Ppi = PpiList->Ppi;
      return EFI_SUCCESS;
    }
  }

  return EFI_NOT_FOUND;
}

#ifdef PABL_NP05J_DXE_TRIAL
STATIC
VOID
WriteTrialMessage (
  IN CONST CHAR8 *Message,
  IN UINTN Length
  )
{
#if defined(USE_SCREEN_FOR_SERIAL_OUTPUT) && (USE_SCREEN_FOR_SERIAL_OUTPUT == 1)
  SerialPortWriteCritical ((UINT8 *)Message, Length);
#else
  SerialPortWrite ((UINT8 *)Message, Length);
#endif
}

STATIC
BOOLEAN
TrialRangeOverlapsStack (
  IN UINT64  Base,
  IN UINT64  Size,
  IN UINT64  StackBase,
  IN UINT64  StackSize
  )
{
  if ((Size == 0) || (Base >= StackBase + StackSize)) {
    return FALSE;
  }

  return (Base >= StackBase) || (Size > StackBase - Base);
}

STATIC
VOID
ReportTrialHobs (
  IN CONST EFI_HOB_HANDOFF_INFO_TABLE  *HobList,
  IN UINTN                           StackBase,
  IN UINTN                           StackSize
  )
{
  CONST EFI_HOB_GENERIC_HEADER     *Header;
  CONST EFI_HOB_MEMORY_ALLOCATION  *Allocation;
  CONST CHAR8                      *Note;
  UINTN                           Cursor;
  UINTN                           Last;
  UINTN                           Length;
  CHAR8                           Buffer[192];

  Length = AsciiSPrint (
             Buffer, sizeof (Buffer),
             "NP05J DXE_TRIAL: PHIT @%016lx type=%04x length=%04x reserved=%08x version=%08x boot=%08x\r\n",
             (UINT64)(UINTN)HobList, HobList->Header.HobType, HobList->Header.HobLength,
             HobList->Header.Reserved, HobList->Version, HobList->BootMode
             );
  WriteTrialMessage (Buffer, Length);
  Length = AsciiSPrint (
             Buffer, sizeof (Buffer),
             "NP05J DXE_TRIAL: PHIT mem=[%016lx,%016lx) free=[%016lx,%016lx) endOfHobList=%016lx%a\r\n",
             HobList->EfiMemoryBottom, HobList->EfiMemoryTop, HobList->EfiFreeMemoryBottom,
             HobList->EfiFreeMemoryTop, HobList->EfiEndOfHobList,
             (HobList->EfiFreeMemoryTop > StackBase) ? " WARNING free top above stack base" : ""
             );
  WriteTrialMessage (Buffer, Length);

  Cursor = (UINTN)HobList;
  Last   = (UINTN)HobList->EfiEndOfHobList;
  if ((Last < Cursor) || ((Last & 7U) != 0) || (StackBase < sizeof (*Header)) ||
      (Last > StackBase - sizeof (*Header)) ||
      (HobList->EfiFreeMemoryBottom < Last + sizeof (*Header))) {
    STATIC CONST CHAR8  Message[] = "NP05J DXE_TRIAL: HOB walk skipped: invalid bounds\r\n";

    WriteTrialMessage (Message, sizeof (Message) - 1);
    return;
  }

  while (Cursor < Last) {
    Header = (CONST EFI_HOB_GENERIC_HEADER *)Cursor;
    if ((Last - Cursor < sizeof (*Header)) || (Header->HobLength < sizeof (*Header)) ||
        ((Header->HobLength & 7U) != 0) || (Header->HobLength > Last - Cursor) ||
        (Header->HobType == EFI_HOB_TYPE_END_OF_HOB_LIST)) {
      Length = AsciiSPrint (Buffer, sizeof (Buffer), "NP05J DXE_TRIAL: invalid HOB at %016lx\r\n", (UINT64)Cursor);
      WriteTrialMessage (Buffer, Length);
      return;
    }

    if ((Header->HobType == EFI_HOB_TYPE_MEMORY_ALLOCATION) && (Header->HobLength >= sizeof (*Allocation))) {
      Allocation = (CONST EFI_HOB_MEMORY_ALLOCATION *)Header;
      Note = "";
      if (CompareGuid (&Allocation->AllocDescriptor.Name, &gEfiHobMemoryAllocStackGuid) &&
          (Allocation->AllocDescriptor.MemoryBaseAddress == StackBase) &&
          (Allocation->AllocDescriptor.MemoryLength == StackSize)) {
        Note = " (Stack HOB)";
      } else if (TrialRangeOverlapsStack (Allocation->AllocDescriptor.MemoryBaseAddress,
                                         Allocation->AllocDescriptor.MemoryLength, StackBase, StackSize)) {
        Note = " WARNING overlaps stack";
      }
      Length = AsciiSPrint (
                 Buffer, sizeof (Buffer),
                 "NP05J DXE_TRIAL: alloc HOB @%016lx name=%g base=%016lx len=%016lx type=%u%a\r\n",
                 (UINT64)Cursor, &Allocation->AllocDescriptor.Name, Allocation->AllocDescriptor.MemoryBaseAddress,
                 Allocation->AllocDescriptor.MemoryLength, Allocation->AllocDescriptor.MemoryType, Note
                 );
      WriteTrialMessage (Buffer, Length);
      if ((Header->HobLength >= sizeof (EFI_HOB_MEMORY_ALLOCATION_MODULE)) &&
          CompareGuid (&Allocation->AllocDescriptor.Name, &gEfiHobMemoryAllocModuleGuid)) {
        CONST EFI_HOB_MEMORY_ALLOCATION_MODULE  *Module = (CONST EFI_HOB_MEMORY_ALLOCATION_MODULE *)Header;

        Length = AsciiSPrint (
                   Buffer, sizeof (Buffer), "NP05J DXE_TRIAL: module=%g entry=%016lx\r\n",
                   &Module->ModuleName, Module->EntryPoint
                   );
        WriteTrialMessage (Buffer, Length);
      }
    } else if ((Header->HobType == EFI_HOB_TYPE_FV) && (Header->HobLength >= sizeof (EFI_HOB_FIRMWARE_VOLUME))) {
      CONST EFI_HOB_FIRMWARE_VOLUME  *Fv = (CONST EFI_HOB_FIRMWARE_VOLUME *)Header;

      Length = AsciiSPrint (
                 Buffer, sizeof (Buffer), "NP05J DXE_TRIAL: FV HOB @%016lx base=%016lx len=%016lx%a\r\n",
                 (UINT64)Cursor, Fv->BaseAddress, Fv->Length,
                 TrialRangeOverlapsStack (Fv->BaseAddress, Fv->Length, StackBase, StackSize)
                   ? " WARNING overlaps stack" : ""
                 );
      WriteTrialMessage (Buffer, Length);
    }

    Cursor += Header->HobLength;
  }

  Header = (CONST EFI_HOB_GENERIC_HEADER *)Last;
  if ((Header->HobType != EFI_HOB_TYPE_END_OF_HOB_LIST) || (Header->HobLength != sizeof (*Header))) {
    Length = AsciiSPrint (Buffer, sizeof (Buffer), "NP05J DXE_TRIAL: invalid end HOB at %016lx\r\n", (UINT64)Last);
    WriteTrialMessage (Buffer, Length);
  }
}

STATIC
EFI_STATUS
CheckTrialMmu (
  IN CONST CHAR8  *Stage
  )
{
  UINT64  CurrentEl;
  UINT64  Sctlr;
  UINT64  Ttbr0;
  UINT64  Tcr;
  UINT64  Vbar;
  CHAR8   Buffer[160];
  UINTN   Length;

  __asm__ __volatile__ ("mrs %0, CurrentEL" : "=r" (CurrentEl));
  if (CurrentEl == 4) {
    __asm__ __volatile__ (
      "mrs %0, sctlr_el1\n\tmrs %1, ttbr0_el1\n\tmrs %2, tcr_el1\n\tmrs %3, vbar_el1"
      : "=r" (Sctlr), "=r" (Ttbr0), "=r" (Tcr), "=r" (Vbar)
      );
  } else if (CurrentEl == 8) {
    __asm__ __volatile__ (
      "mrs %0, sctlr_el2\n\tmrs %1, ttbr0_el2\n\tmrs %2, tcr_el2\n\tmrs %3, vbar_el2"
      : "=r" (Sctlr), "=r" (Ttbr0), "=r" (Tcr), "=r" (Vbar)
      );
  } else {
    return EFI_UNSUPPORTED;
  }

  Length = AsciiSPrint (
             Buffer, sizeof (Buffer),
             "NP05J DXE_TRIAL: EL%u SCTLR=0x%lx TTBR0=0x%lx TCR=0x%lx VBAR=0x%lx (%a)\r\n",
             (UINT32)(CurrentEl >> 2), Sctlr, Ttbr0, Tcr, Vbar, Stage
             );
  WriteTrialMessage (Buffer, Length);

  // MemoryPeim can report success even if the upstream MMU setup failed.
  return (Sctlr & BIT0) != 0 ? EFI_SUCCESS : EFI_DEVICE_ERROR;
}

STATIC
EFI_STATUS
CheckTrialTranslation (
  IN CONST CHAR8  *Region,
  IN UINT64       Address,
  IN BOOLEAN      WriteAccess
  )
{
  CONST UINT64 PageMask = 0x000FFFFFFFFFF000ULL;
  UINT64       Par;
  UINT64       CurrentEl;
  CHAR8        Buffer[128];
  UINTN        Length;

  // AT reports the active data translation without accessing the page.
  // A successful read translation alone does not check execute permission.
  __asm__ __volatile__ ("mrs %0, CurrentEL" : "=r" (CurrentEl));
  if (CurrentEl == 4) {
    if (WriteAccess) {
      __asm__ __volatile__ ("at s1e1w, %0" :: "r" (Address) : "memory");
    } else {
      __asm__ __volatile__ ("at s1e1r, %0" :: "r" (Address) : "memory");
    }
  } else if (CurrentEl == 8) {
    if (WriteAccess) {
      __asm__ __volatile__ ("at s1e2w, %0" :: "r" (Address) : "memory");
    } else {
      __asm__ __volatile__ ("at s1e2r, %0" :: "r" (Address) : "memory");
    }
  } else {
    return EFI_UNSUPPORTED;
  }
  __asm__ __volatile__ ("isb\n\tmrs %0, par_el1" : "=r" (Par) :: "memory");
  if (((Par & BIT0) == 0) && ((Par & PageMask) == (Address & PageMask))) {
    return EFI_SUCCESS;
  }

  Length = AsciiSPrint (
             Buffer, sizeof (Buffer),
             "NP05J DXE_TRIAL: %a translation failed (VA=%016lx PAR_EL1=%016lx)\r\n",
             Region, Address, Par
             );
  WriteTrialMessage (Buffer, Length);
  return EFI_NO_MAPPING;
}

STATIC
VOID
StopTrialHandoff (
  IN CONST CHAR8 *Stage,
  IN EFI_STATUS  Status
  )
{
  CHAR8 Buffer[100];
  UINTN Length;

  Length = AsciiSPrint (Buffer, sizeof (Buffer), "NP05J DXE_TRIAL: %a failed: %r\r\n", Stage, Status);
  WriteTrialMessage (Buffer, Length);
  for (;;) {
    CpuDeadLoop ();
  }
}

STATIC
VOID
EFIAPI
EnterTrialDxeCore (
  IN VOID *HobList,
  IN VOID *Entry
  )
{
  typedef VOID (EFIAPI *DXE_ENTRY)(VOID *HobStart);
  EFI_STATUS  Status;
  CHAR8       Buffer[128];
  UINTN       Length;
  UINT64      StackPointer;
  UINT64      StackSelect;

  __asm__ __volatile__ ("mov %0, sp\n\tmrs %1, SPSel" : "=r" (StackPointer), "=r" (StackSelect));
  Length = AsciiSPrint (
             Buffer, sizeof (Buffer),
             "NP05J DXE_TRIAL: switched stack (SP=0x%lx) SPSel=%u HOB=0x%lx\r\n",
             StackPointer, (UINT32)StackSelect, (UINT64)(UINTN)HobList
             );
  WriteTrialMessage (Buffer, Length);

  Status = CheckTrialMmu ("DXE transfer");
  if (EFI_ERROR (Status)) {
    StopTrialHandoff ("DXE transfer MMU", Status);
  }
  Status = CheckTrialTranslation ("DXE entry read", (UINTN)Entry, FALSE);
  if (EFI_ERROR (Status)) {
    StopTrialHandoff ("DXE transfer", Status);
  }

  Length = AsciiSPrint (
             Buffer, sizeof (Buffer),
             "NP05J DXE_TRIAL: DXE transfer ready entry=0x%lx HOB=0x%lx\r\n",
             (UINT64)(UINTN)Entry, (UINT64)(UINTN)HobList
             );
  WriteTrialMessage (Buffer, Length);

  ((DXE_ENTRY)(UINTN)Entry)(HobList);
  StopTrialHandoff ("DXE Core returned", EFI_DEVICE_ERROR);
}

STATIC
EFI_STATUS
StartTrialDxeCore (
  IN EFI_HOB_HANDOFF_INFO_TABLE *HobList,
  IN UINTN                     StackBase,
  IN UINTN                     StackSize
  )
{
  EFI_STATUS           Status;
  EFI_PEI_FV_HANDLE    Volume;
  EFI_PEI_FILE_HANDLE  File;
  EFI_FV_FILE_INFO     FileInfo;
  EFI_FV_INFO          VolumeInfo;
  VOID                 *PeImage;
  EFI_PHYSICAL_ADDRESS ImageBase = 0;
  EFI_PHYSICAL_ADDRESS Entry = 0;
  UINT64               ImageSize = 0;
  UINT64               FvBase;
  UINT64               FvEnd;
  UINT64               ImageEnd;
  UINT64               FreeTopBefore;
  UINTN                StackTop;
  CHAR8                Buffer[160];
  UINTN                Length;

  // The first standard FV HOB describes the compact FD at E4C, not the
  // decompressed FV or the relocated DXE Core entry.
  Status = FfsFindNextVolume (0, &Volume);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  if (((UINTN)Volume != FixedPcdGet64 (PcdFvBaseAddress)) ||
      (((EFI_FIRMWARE_VOLUME_HEADER *)Volume)->FvLength != FixedPcdGet32 (PcdFvSize))) {
    return EFI_COMPROMISED_DATA;
  }
  FreeTopBefore = HobList->EfiFreeMemoryTop;
  Status = DecompressFirstFv ();
  Length = AsciiSPrint (
             Buffer, sizeof (Buffer),
             "NP05J DXE_TRIAL: DecompressFirstFv %r free top before=%016lx after=%016lx\r\n",
             Status, FreeTopBefore, HobList->EfiFreeMemoryTop
             );
  WriteTrialMessage (Buffer, Length);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = FfsAnyFvFindFirstFile (EFI_FV_FILETYPE_DXE_CORE, &Volume, &File);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  if (((UINTN)Volume < HobList->EfiMemoryBottom) ||
      ((UINTN)Volume >= StackBase) ||
      (StackBase - (UINTN)Volume < sizeof (EFI_FIRMWARE_VOLUME_HEADER))) {
    return EFI_COMPROMISED_DATA;
  }
  Status = FfsGetVolumeInfo (Volume, &VolumeInfo);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  if ((VolumeInfo.FvSize < sizeof (EFI_FIRMWARE_VOLUME_HEADER)) ||
      (VolumeInfo.FvSize > StackBase - (UINTN)Volume)) {
    return EFI_COMPROMISED_DATA;
  }
  FvBase = (UINTN)Volume;
  FvEnd  = FvBase + VolumeInfo.FvSize;

  Length = AsciiSPrint (
             Buffer, sizeof (Buffer),
             "NP05J DXE_TRIAL: loading DXE core (FV=0x%lx)\r\n",
             FvBase
             );
  WriteTrialMessage (Buffer, Length);

  // PrePi allocates image pages downwards from the PHIT free-memory top.
  // Do not run the loader if its allocation could overwrite the live FV.
  if (HobList->EfiFreeMemoryTop > FvBase) {
    Length = AsciiSPrint (
               Buffer, sizeof (Buffer),
               "NP05J DXE_TRIAL: free memory top 0x%lx is above FV base 0x%lx\r\n",
               HobList->EfiFreeMemoryTop, FvBase
               );
    WriteTrialMessage (Buffer, Length);
    return EFI_COMPROMISED_DATA;
  }

  Status = FfsGetFileInfo (File, &FileInfo);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = FfsFindSectionData (EFI_SECTION_PE32, File, &PeImage);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  FreeTopBefore = HobList->EfiFreeMemoryTop;
  Status = LoadPeCoffImage (PeImage, &ImageBase, &ImageSize, &Entry);
  Length = AsciiSPrint (
             Buffer, sizeof (Buffer),
             "NP05J DXE_TRIAL: LoadPeCoffImage %r PE source=%016lx result=%016lx len=%016lx%a\r\n",
             Status, (UINT64)(UINTN)PeImage, ImageBase, ImageSize,
             !EFI_ERROR (Status) && TrialRangeOverlapsStack (ImageBase, ImageSize, StackBase, StackSize)
               ? " WARNING overlaps stack" : ""
             );
  WriteTrialMessage (Buffer, Length);
  Length = AsciiSPrint (
             Buffer, sizeof (Buffer), "NP05J DXE_TRIAL: LoadPeCoffImage free top before=%016lx after=%016lx\r\n",
             FreeTopBefore, HobList->EfiFreeMemoryTop
             );
  WriteTrialMessage (Buffer, Length);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  if ((ImageBase < HobList->EfiMemoryBottom) || (ImageBase >= StackBase) ||
      (ImageSize < sizeof (UINT32)) || (ImageSize > StackBase - ImageBase) ||
      (Entry == 0) || (Entry < ImageBase) ||
      (Entry - ImageBase > ImageSize - sizeof (UINT32)) || ((Entry & 3U) != 0)) {
    return EFI_COMPROMISED_DATA;
  }
  ImageEnd = ImageBase + ImageSize;
  if ((ImageBase < FvEnd) && (FvBase < ImageEnd)) {
    Length = AsciiSPrint (
               Buffer, sizeof (Buffer),
               "NP05J DXE_TRIAL: FV [0x%lx,0x%lx) overlaps DXE [0x%lx,0x%lx)\r\n",
               FvBase, FvEnd, ImageBase, ImageEnd
               );
    WriteTrialMessage (Buffer, Length);
    return EFI_COMPROMISED_DATA;
  }

  StackTop = StackBase + StackSize - CPU_STACK_ALIGNMENT;
  Status = CheckTrialTranslation ("DXE entry read", Entry, FALSE);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = CheckTrialTranslation ("DXE stack write", StackTop, TRUE);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  BuildModuleHob (&FileInfo.FileName, ImageBase, EFI_PAGES_TO_SIZE (EFI_SIZE_TO_PAGES (ImageSize)), Entry);

  Length = AsciiSPrint (
             Buffer, sizeof (Buffer),
             "NP05J DXE_TRIAL: PHIT=0x%lx memory=[0x%lx,0x%lx) stack reservation=[0x%lx,0x%lx)\r\n",
             (UINT64)(UINTN)HobList, HobList->EfiMemoryBottom, HobList->EfiMemoryTop,
             (UINT64)StackBase, (UINT64)(StackBase + StackSize)
             );
  WriteTrialMessage (Buffer, Length);

  Length = AsciiSPrint (
             Buffer, sizeof (Buffer),
             "NP05J DXE_TRIAL: DXE base=0x%lx entry=0x%lx stack=0x%lx\r\n",
             ImageBase, Entry, (UINT64)StackBase
             );
  WriteTrialMessage (Buffer, Length);
  Length = AsciiSPrint (
             Buffer, sizeof (Buffer),
             "NP05J DXE_TRIAL: FV=[0x%lx,0x%lx) DXE=[0x%lx,0x%lx) entry insn=%08x\r\n",
             FvBase, FvEnd, ImageBase, ImageEnd, *(CONST UINT32 *)(UINTN)Entry
             );
  WriteTrialMessage (Buffer, Length);

  ReportTrialHobs (HobList, StackBase, StackSize);

  // Use the stack already reserved at the top of the heap and advertised
  // by BuildStackHob. LoadPeCoffImage has already synchronized the relocated
  // code; keep the active MMU, caches and SEC vectors for the DXE takeover.
  SwitchStack (
    EnterTrialDxeCore,
    HobList,
    (VOID *)(UINTN)Entry,
    (VOID *)StackTop
    );
  return EFI_DEVICE_ERROR;
}
#endif

VOID
PrePiMain (
  IN  UINT64  StartTimeStamp,
  IN  UINT64  AblFdtAddr
  )
{
  EFI_HOB_HANDOFF_INFO_TABLE  *HobList;
  ARM_MP_CORE_INFO_PPI        *ArmMpCoreInfoPpi;
  UINTN                       ArmCoreCount;
  ARM_CORE_INFO               *ArmCoreInfoTable;
  EFI_STATUS                  Status;
  CHAR8                       Buffer[100];
  UINTN                       CharCount;
  UINTN                       StacksSize;
  FIRMWARE_SEC_PERFORMANCE    Performance;
/////////////////////////////////////////////
// Patch: call lk scheduler related function.
  STATIC BOOLEAN              SchedulerBooted      = FALSE;
  UINT32                      EnableMultiThreading = 0;
/////////////////////////////////////////////

  DXE_MEMORY_PROTECTION_SETTINGS DxeSettings;
  MM_MEMORY_PROTECTION_SETTINGS  MmSettings;

  UINTN MemoryBase     = 0;
  UINTN MemorySize     = 0;
  UINTN UefiMemoryBase = 0;
  UINTN UefiMemorySize = 0;
  UINTN StacksBase     = 0;

  ARM_MEMORY_REGION_DESCRIPTOR_EX DxeHeap;
  ARM_MEMORY_REGION_DESCRIPTOR_EX UefiStack;
  ARM_MEMORY_REGION_DESCRIPTOR_EX UefiFd;
#ifdef PABL_NP05J_DXE_TRIAL
  UINT64  TrialCurrentEl;
  UINT64  TrialTtbrBefore;
  UINT64  TrialTtbrAfter;
#endif

  Status = LocateMemoryMapAreaByName("DXE Heap", &DxeHeap);
  ASSERT_EFI_ERROR (Status);

  Status = LocateMemoryMapAreaByName("UEFI Stack", &UefiStack);
  ASSERT_EFI_ERROR (Status);

  Status = LocateMemoryMapAreaByName("UEFI FD", &UefiFd);
  ASSERT_EFI_ERROR (Status);

  // Declare UEFI region
  MemoryBase     = FixedPcdGet32(PcdSystemMemoryBase);
  MemorySize     = FixedPcdGet32(PcdSystemMemorySize);
  UefiMemoryBase = DxeHeap.Address;
  UefiMemorySize = DxeHeap.Length;
  StacksBase     = UefiStack.Address;
  StacksSize     = UefiStack.Length;
  StacksBase     = UefiMemoryBase + UefiMemorySize - StacksSize;

  // If ensure the FD is either part of the System Memory or totally outside of the System Memory (XIP)
  ASSERT (
    IS_XIP () ||
    ((UefiFd.Address >= MemoryBase) &&
     ((UINT64)(UefiFd.Address + UefiFd.Length) <= (UINT64)mSystemMemoryEnd))
    );

  // Initialize the architecture specific bits
  ArchInitialize ();

  // Initialize the Serial Port
  SerialPortInitialize ();
#if defined(USE_SCREEN_FOR_SERIAL_OUTPUT) && (USE_SCREEN_FOR_SERIAL_OUTPUT == 1)
  if (!FixedPcdGetBool (PcdPablEarlyVerboseScreenLog)) {
    FbConInitSilentBoot ();
  }
#endif
  CharCount = AsciiSPrint (
                Buffer,
                sizeof (Buffer),
                "UEFI firmware (version %s built at %a on %a)\n\r",
                (CHAR16 *)PcdGetPtr (PcdFirmwareVersionString),
                __TIME__,
                __DATE__
                );

  SerialPortWrite ((UINT8 *)Buffer, CharCount);

  CharCount = AsciiSPrint (
                Buffer,
                sizeof (Buffer),
                "PrePi: ABL FDT handoff x0=0x%016lx\n\r",
                AblFdtAddr
                );
  SerialPortWrite ((UINT8 *)Buffer, CharCount);

  if (FixedPcdGetBool (PcdBootHwWdogGuard)) {
    UINT32 WdogMs = FixedPcdGet32 (PcdBootHwWdogTimeoutMs);
    UINT64 SetRet = 0;
    UINT64 EnRet  = 0;

    PablGhWdogArm (WdogMs, &SetRet, &EnRet);
    CharCount = AsciiSPrint (
                  Buffer,
                  sizeof (Buffer),
                  "PrePi: HW WDOG guard armed (%u ms, set=0x%x en=0x%x)\n\r",
                  WdogMs,
                  (UINT32)SetRet,
                  (UINT32)EnRet
                  );
    SerialPortWrite ((UINT8 *)Buffer, CharCount);
  }


  // Initialize the Debug Agent for Source Level Debugging
  InitializeDebugAgent (DEBUG_AGENT_INIT_POSTMEM_SEC, NULL, NULL);
  SaveAndSetDebugTimerInterrupt (TRUE);

  // Declare the PI/UEFI memory region
  HobList = HobConstructor (
              (VOID *)UefiMemoryBase,
              UefiMemorySize,
              (VOID *)UefiMemoryBase,
              (VOID *)StacksBase // The top of the UEFI Memory is reserved for the stacks
              );
  PrePeiSetHobList (HobList);

  // Initialize MMU and Memory HOBs (Resource Descriptor HOBs)
  if (FixedPcdGetBool (PcdPablEarlyVerboseScreenLog)) {
    DEBUG ((EFI_D_INFO, "PrePi: enter MemoryPeim (base=0x%lx size=0x%lx)\n", (UINT64)UefiMemoryBase, (UINT64)UefiMemorySize));
  }
#ifdef PABL_NP05J_DXE_TRIAL
  __asm__ __volatile__ ("mrs %0, CurrentEL" : "=r" (TrialCurrentEl));
  if (TrialCurrentEl == 4) {
    __asm__ __volatile__ ("mrs %0, ttbr0_el1" : "=r" (TrialTtbrBefore) :: "memory");
  }
#endif
  Status = MemoryPeim (UefiMemoryBase, UefiMemorySize);
#ifdef PABL_NP05J_DXE_TRIAL
  if (TrialCurrentEl == 4) {
    __asm__ __volatile__ ("mrs %0, ttbr0_el1" : "=r" (TrialTtbrAfter) :: "memory");
    CharCount = AsciiSPrint (
                  Buffer, sizeof (Buffer),
                  "NP05J DXE_TRIAL: MemoryPeim TTBR0_EL1 before=%016lx after=%016lx\r\n",
                  TrialTtbrBefore, TrialTtbrAfter
                  );
    WriteTrialMessage (Buffer, CharCount);
  }
  CharCount = AsciiSPrint (
                Buffer, sizeof (Buffer),
                "NP05J DXE_TRIAL: MemoryPeim=%r\r\n",
                Status
                );
  WriteTrialMessage (Buffer, CharCount);
  if (EFI_ERROR (Status)) {
    StopTrialHandoff ("MemoryPeim", Status);
  }
  Status = CheckTrialMmu ("after MemoryPeim");
  if (EFI_ERROR (Status)) {
    StopTrialHandoff ("PrePi MMU", Status);
  }
#endif
  ASSERT_EFI_ERROR (Status);
  if (FixedPcdGetBool (PcdPablEarlyVerboseScreenLog)) {
    DEBUG ((EFI_D_INFO, "PrePi: MemoryPeim OK\n"));
  }

  BuildGuidDataHob (&gPablAblFdtHobGuid, &AblFdtAddr, sizeof (AblFdtAddr));

  BuildStackHob (StacksBase, StacksSize);

  // TODO: Call CpuPei as a library
  BuildCpuHob (ArmGetPhysicalAddressBits (), PcdGet8 (PcdPrePiCpuIoSize));

  if (ArmIsMpCore ()) {
    // Only MP Core platform need to produce gArmMpCoreInfoPpiGuid
    Status = GetPlatformPpi (&gArmMpCoreInfoPpiGuid, (VOID **)&ArmMpCoreInfoPpi);

    // On MP Core Platform we must implement the ARM MP Core Info PPI (gArmMpCoreInfoPpiGuid)
    ASSERT_EFI_ERROR (Status);

    // Build the MP Core Info Table
    ArmCoreCount = 0;
    Status       = ArmMpCoreInfoPpi->GetMpCoreInfo (&ArmCoreCount, &ArmCoreInfoTable);
    if (!EFI_ERROR (Status) && (ArmCoreCount > 0)) {
      // Build MPCore Info HOB
      BuildGuidDataHob (&gArmMpCoreInfoGuid, ArmCoreInfoTable, sizeof (ARM_CORE_INFO) * ArmCoreCount);
    }
  }

  // Store timer value logged at the beginning of firmware image execution
  Performance.ResetEnd = GetTimeInNanoSecond (StartTimeStamp);

  // Build SEC Performance Data Hob
  BuildGuidDataHob (&gEfiFirmwarePerformanceGuid, &Performance, sizeof (Performance));

  // Set the Boot Mode
  SetBootMode (ArmPlatformGetBootMode ());

  // Initialize Platform HOBs (CpuHob and FvHob)
  if (FixedPcdGetBool (PcdPablEarlyVerboseScreenLog)) {
    DEBUG ((EFI_D_INFO, "PrePi: enter PlatformPeim\n"));
  }
  Status = PlatformPeim ();
#ifdef PABL_NP05J_DXE_TRIAL
  if (EFI_ERROR (Status)) {
    StopTrialHandoff ("PlatformPeim", Status);
  }
#endif
  ASSERT_EFI_ERROR (Status);
  if (FixedPcdGetBool (PcdPablEarlyVerboseScreenLog)) {
    DEBUG ((EFI_D_INFO, "PrePi: PlatformPeim OK\n"));
  }

  DxeSettings =
      (DXE_MEMORY_PROTECTION_SETTINGS)DXE_MEMORY_PROTECTION_SETTINGS_OFF;
  MmSettings =
      (MM_MEMORY_PROTECTION_SETTINGS)MM_MEMORY_PROTECTION_SETTINGS_OFF;

  BuildGuidDataHob(
      &gDxeMemoryProtectionSettingsGuid, &DxeSettings, sizeof(DxeSettings));

  BuildGuidDataHob(
      &gMmMemoryProtectionSettingsGuid, &MmSettings, sizeof(MmSettings));

  // Now, the HOB List has been initialized, we can register performance information
  PERF_START (NULL, "PEI", NULL, StartTimeStamp);

  // SEC phase needs to run library constructors by hand.
  ProcessLibraryConstructorList ();
#ifdef PABL_NP05J_DXE_TRIAL
  Status = StartTrialDxeCore (HobList, StacksBase, StacksSize);
  ReportTrialHobs (HobList, StacksBase, StacksSize);
  StopTrialHandoff ("DXE handoff", Status);
#endif
/////////////////////////////////////////////
// Patch: call lk scheduler related function.
//
  // Try start scheduler
  Status = LocateConfigurationMapUINT32ByName("EnableMultiThreading", &EnableMultiThreading);
  if (!EFI_ERROR(Status) && EnableMultiThreading && !SchedulerBooted){
    // Start up scheduler
    SchedulerBooted = TRUE;
    // Backup Service Table
    PeiServiceTablePtr = (VOID *)ArmReadTpidrurw();
    StartUpScheduler(PeiContinueBoot, &_ModuleEntryPoint);
  }

  PeiContinueBoot(NULL);
}

VOID
PeiContinueBoot(VOID* ARGS)
{
  EFI_STATUS Status;

  // Restore Service Table if needed
  if (PeiServiceTablePtr != NULL)
    ArmWriteTpidrurw((UINTN)PeiServiceTablePtr);
//
/////////////////////////////////////////////
  // Assume the FV that contains the SEC (our code) also contains a compressed FV.
  Status = DecompressFirstFv ();
  ASSERT_EFI_ERROR (Status);

  // Load the DXE Core and transfer control to it
  Status = LoadDxeCoreFromFv (NULL, 0);
  ASSERT_EFI_ERROR (Status);
}

VOID
CEntryPoint (
  IN UINTN   MpId,
  IN UINT64  AblFdtAddr
  )
{
  UINT64  StartTimeStamp;
  EFI_STATUS Status;
  ARM_MEMORY_REGION_DESCRIPTOR_EX UefiFd;

  // Initialize the platform specific controllers
  ArmPlatformInitialize (0);

  if (PerformanceMeasurementEnabled ()) {
    // Initialize the Timer Library to setup the Timer HW controller
    TimerConstructor ();
    // We cannot call yet the PerformanceLib because the HOB List has not been initialized
    StartTimeStamp = GetPerformanceCounter ();
  } else {
    StartTimeStamp = 0;
  }

  // Data Cache enabled on Primary core when MMU is enabled.
  ArmDisableDataCache ();
  // Invalidate instruction cache
  ArmInvalidateInstructionCache ();
  // Enable Instruction Caches on all cores.
  ArmEnableInstructionCache ();

  // Define the Global Variable region when we are not running in XIP
  if (!IS_XIP ()) {
    if (ArmIsMpCore ()) {
      // Signal the Global Variable Region is defined (event: ARM_CPU_EVENT_DEFAULT)
      ArmCallSEV ();
    }
  }

  Status = LocateMemoryMapAreaByName("UEFI FD", &UefiFd);
  ASSERT_EFI_ERROR (Status);

  InvalidateDataCacheRange (
    (VOID *)UefiFd.Address,
    UefiFd.Length
    );

  // Goto primary Main.
  PrePiMain (StartTimeStamp, AblFdtAddr);

  // DXE Core should always load and never return
  ASSERT (FALSE);
}
////////////////////////////////////////////
// Patch: call lk scheduler related function.
VOID
SecondaryCoreCEntry (
  IN UINTN CpuIdx
  )
{
  // Jump to the secondary entry we found in XBL Sec
  BootSecondaryCpu (CpuIdx);
}
////////////////////////////////////////////
