[PcdsFixedAtBuild.common]
  # 11.0.17 原厂 vendor/build.prop 声明主显示方向为 ORIENTATION_270。
  # 骨架使用 2400×1504 的输出尺寸，原厂 GOP 模式仍待核对。
  gAndromedaPkgTokenSpaceGuid.PcdMipiFrameBufferWidth|2400
  gAndromedaPkgTokenSpaceGuid.PcdMipiFrameBufferHeight|1504
  # 下列 GOP 行跨度按 4 B/像素计算，均待同一原厂显示模式实测。
  # 9,600 B/行满足 128 B 对齐。若要求 256 B 行对齐，最小候选值为 9,728 B/行。
  # TODO<NP05J 原厂 GOP 同模式 EFI_GRAPHICS_OUTPUT_MODE_INFORMATION> 核对 PixelsPerScanLine、PixelFormat 和实际行跨度。
  # TODO<NP05J 原厂平台资源描述> 核对其余固定 PCD。

[PcdsDynamicDefault.common]
  gEfiMdeModulePkgTokenSpaceGuid.PcdVideoHorizontalResolution|2400
  gEfiMdeModulePkgTokenSpaceGuid.PcdVideoVerticalResolution|1504
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupVideoHorizontalResolution|2400
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupVideoVerticalResolution|1504
