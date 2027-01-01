[PcdsFixedAtBuild.common]
  # Same-slot _b display readback: hactive=2400, vactive=1504.
  gAndromedaPkgTokenSpaceGuid.PcdMipiFrameBufferWidth|2400
  gAndromedaPkgTokenSpaceGuid.PcdMipiFrameBufferHeight|1504
  # Device product identifier; replaces the shared Pakala default.
  gAndromedaPkgTokenSpaceGuid.PcdABLProduct|"np05j"

  # UNVERIFIED_TRIAL only: this nominal 12 GiB candidate is enabled only by
  # scripts/build_np05j_firmware.sh --unverified-trial. Linux live-DTB RAM
  # intervals sum to 0x2CC0AF000 bytes; that does not establish installed DRAM
  # size or the post-ABL handoff map. Outside trial, this file leaves the PCD
  # unassigned; any upstream default is not NP05J evidence.
!ifdef PABL_NP05J_UNVERIFIED_TRIAL
  gArmTokenSpaceGuid.PcdSystemMemorySize|$(PABL_NP05J_TRIAL_SYSTEM_MEMORY_SIZE)
  gQcomTokenSpaceGuid.PcdPablNoAvbSupported|FALSE
!endif

  # PcdMipiFrameBufferPixelBpp, device SMBIOS identity, OEM capability flags,
  # watchdog policy, and safe-area settings remain unassigned.

[PcdsDynamicDefault.common]
  # Mirror the observed panel mode for GOP and Setup.
  gEfiMdeModulePkgTokenSpaceGuid.PcdVideoHorizontalResolution|2400
  gEfiMdeModulePkgTokenSpaceGuid.PcdVideoVerticalResolution|1504
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupVideoHorizontalResolution|2400
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupVideoVerticalResolution|1504

  # Console grid derived from the shared 8x19 glyph metrics.
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupConOutColumn|300
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupConOutRow|79
  gEfiMdeModulePkgTokenSpaceGuid.PcdConOutColumn|300
  gEfiMdeModulePkgTokenSpaceGuid.PcdConOutRow|79

!ifdef PABL_NP05J_UNVERIFIED_TRIAL
[BuildOptions.common]
  *_*_*_CC_FLAGS = -DPABL_NP05J_DXE_TRIAL
!endif
