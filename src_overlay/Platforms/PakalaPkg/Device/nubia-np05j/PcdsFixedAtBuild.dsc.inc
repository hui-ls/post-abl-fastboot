[PcdsFixedAtBuild.common]
  # Same-slot _b display readback: hactive=2400, vactive=1504.
  gAndromedaPkgTokenSpaceGuid.PcdMipiFrameBufferWidth|2400
  gAndromedaPkgTokenSpaceGuid.PcdMipiFrameBufferHeight|1504
  # Device product identifier; replaces the shared Pakala default.
  gAndromedaPkgTokenSpaceGuid.PcdABLProduct|"np05j"

  # DRAFT_UNVERIFIED / TODO: PcdSystemMemorySize is intentionally unset; the
  # static XBL partitions do not establish total RAM or the ABL handoff map.
  # PcdMipiFrameBufferPixelBpp, device SMBIOS identity, OEM capability flags,
  # watchdog policy, and safe-area settings also remain unassigned here.
  # Package defaults, if any, are not NP05J evidence; do not copy per-device
  # values from another profile.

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
