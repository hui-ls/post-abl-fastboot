/** @file
  NP05J DXE_TRIAL driver start diagnostics.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef NP05J_DXE_TRIAL_DIAGNOSTICS_H_
#define NP05J_DXE_TRIAL_DIAGNOSTICS_H_

#include <Uefi.h>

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
