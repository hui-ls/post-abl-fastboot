/** @file
  NP05J DXE_TRIAL dispatcher and driver start diagnostics.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef NP05J_DXE_TRIAL_DIAGNOSTICS_H_
#define NP05J_DXE_TRIAL_DIAGNOSTICS_H_

#include <Uefi.h>

typedef enum {
  Np05jDxeTrialDispNone,
  Np05jDxeTrialDispEnter,
  Np05jDxeTrialDispQueueCheck,
  Np05jDxeTrialDispQueueReady,
  Np05jDxeTrialDispPreStartImage
} NP05J_DXE_TRIAL_DISPATCH_STEP;

extern volatile UINT32  gNp05jDxeTrialDispatchStep;

STATIC inline VOID
Np05jDxeTrialRecordDispatchStep (
  IN NP05J_DXE_TRIAL_DISPATCH_STEP  Step
  )
{
  // A single aligned store publishes the step to the same-core exception handler.
  gNp05jDxeTrialDispatchStep = (UINT32)Step;
  // Keep subsequent memory accesses after the checkpoint.
  __asm__ __volatile__ ("" ::: "memory");
}

EFI_STATUS
EFIAPI
Np05jDxeTrialStartImage (
  IN EFI_HANDLE      ImageHandle,
  IN CONST EFI_GUID  *FileGuid
  );

UINT64
EFIAPI
Np05jDxeTrialRecordStart (
  IN CONST EFI_GUID  *FileGuid,
  IN UINTN           ImageBase,
  IN UINTN           EntryPoint,
  IN UINT64          Sp
  );

VOID
EFIAPI
Np05jDxeTrialRecordDone (
  IN UINT64      Number,
  IN EFI_STATUS  Status,
  IN UINT64      Sp
  );

#endif
