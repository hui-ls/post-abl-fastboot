# NP05J 阻塞与输入桩归档（2026-12-31）

[返回 NP05J 适配记录](nubia-np05j.md) | [返回 README](../../README.md)

本记录是 `np05j-exp-e4c` 的事实性补充，后续更新 `docs/adaptation/nubia-np05j.md` 中“目标路径尚缺 / 是否采用空桩待定”的早期状态；本记录只确认路径桩已存在，不关闭相应证据 gate。审计操作前 HEAD 为 `fb717122fbf0c89db3f19eb898a6e2d2384dc668`，`origin/main` 为 `615c1327609c4cf35bffe8cc0726d63dc524c365`；设备档案仍为 `build_ready=false`。本次不改设备档案、证据状态或 `origin/main`，不构建、启动、刷写或推送。

## 两个构建输入路径

对照仓库内 8 个 Pakala 小米/联想参考目录，均使用相同的空 DSDT 表头与空根 FDT 桩；其余 9 张包级共享 ACPI 表不属于设备目录缺项。NP05J 现在有以下两个路径，字节内容来自仓库内 `xiaomi-annibale` 参考桩：

| NP05J 路径 | 大小 | SHA-256 | 内容边界 |
| --- | ---: | --- | --- |
| `src_overlay/Platforms/PakalaPkg/Device/nubia-np05j/ACPI/DSDT.aml` | 36 B | `43c3ff62567a55a34818aed21962b240d39af68eedcfc7955ef21ee5e92dd64c` | 仅 ACPI DSDT 表头（声明长度 36），没有 AML 正文或 NP05J 资源描述。 |
| `src_overlay/Platforms/PakalaPkg/Device/nubia-np05j/DeviceTreeBlob/Linux/linux-np05j.dtb` | 72 B | `4ee48e5ae650ede0b5a3548a1fd60e8aea0e71750ea43f8276ceafcd7cb091e0` | 只有空根节点的 minimal FDT；没有设备、`/memory` 或 `compatible` 内容。 |

`ACPI.inc` 将 DSDT 与 9 张共享表作为 ACPI freeform 输入；`FDT.inc` 将 Linux FDT 以 `FirmwareDeviceTree` 名称作为另一项 freeform 输入，平台脚本按 `TARGET_DEVICE` 派生 `linux-np05j.dtb` 文件名。它们证明的是固件卷的构建输入关系，不证明启动后 OS 实际收到的 ACPI/FDT，也不等于 ABL handoff FDT。上述文件仅为符合仓库约定的路径桩；没有把 `runtime.dtb`、`vendor_boot` 或 `dtbo` 中的 Android 专有 DTB 放入 `src_overlay`。

严格 preflight 补桩前有 37 条阻塞诊断，其中两条是“required NP05J input file is absent”；补齐后剩 35 条，这两条路径缺失诊断消失。`linux_fdt` 与 `dsdt` 的 gate 仍是 `DRAFT_UNVERIFIED / TODO`，其来源和 SHA-256 证据仍未登记，严格预检仍然失败。仓库现有 `verify_rebuilt_images.py` 的声明式提取清单子检查通过：78 个 DXE、75 个 RawFiles、0 个已登记补丁；Android intermediate DTB 未验证。完整镜像校验未运行，因为本次不构建，且该校验要求已有镜像产物。空桩的哈希只用于核对桩文件，不作为设备证据。

## 尚未闭环的 NO-GO 项

| 项目 | 归档事实 | 未闭环条件 |
| --- | --- | --- |
| ABL 内存交接 / `PcdSystemMemorySize` | `huida19.txt` 记录的 `runtime.dtb` SHA-256 为 `3be605e40b459a6aa0984714f5ad0f57c8a0390d5b25bf3e6b6f7254dde23fc6`；其 `/memory/reg` 有 14 个非零区间，合计 `0x2cc0af000`，不能据此证明安装容量或 ABL 交接时的可用区间。固定保留区和仅声明大小的动态池也不能直接相加/相减闭环。仓库静态 XBL 图不是 ABL 图。 | 尚无可核验的 ABL handoff/EFI memory map；`PcdSystemMemorySize` 未设置，`verify.memory_map_checks` 为空，`0xE4C00000` / 4 MiB 仍只是候选。 |
| Android DTB 选择 | 运行态 `androidboot.dtb_idx=5` 尚未映射到 `vendor_boot_b.img` 的具体 FDT 条目。 | `android_dtb_selection`、型号、选中 DTB 哈希及 `bootimg.intermediate_dtb` 仍未确认；固件的 72 B FDT 桩不能替代 Android kernel DTB。 |
| NP05J DSDT / 固件 Linux FDT | 两个所需路径已存在，但内容分别只有 36 B 表头和 72 B 空根；仓库无 `.asl`、`.asi`、`.dsl` 源文件。`huida19.txt` 记录当时 Windows 环境没有 `iasl`、`dtc`。 | 无 NP05J 有正文 DSDT 或真实固件 FDT 来源；两项 gate 的状态、来源和证据哈希均未验证。 |
| DXE 补丁与 `.reloc` | `verify.dxe_binary_patches` 和 `firmware_extract.patched_dxe_sha256` 仍为空。 | 缺少逐驱动补丁偏移、预期原始字节、补丁后哈希及 `.reloc` 冲突审查。 |
| OEM 与 BootImg 元数据 | `oem_profile` 为空；`bootimg.os_version` 与 `bootimg.os_patch_level` 未设置。 | 缺少 NP05J 专属 OEM 能力和 OS 元数据来源。 |

输入来源：外部归档 `huida19.txt`（13,897 B，SHA-256 `7af3569e00f593f70f8565f3d2fe277abd76e8b7d6d8b32f5cce58a919586605`）；本记录只摘录与阻塞判定有关的事实，未将该文件或任何 Android DTB 原始数据复制进仓库。

以上路径补齐不解除任何证据 gate。`build_ready` 保持 `false`，不得将桩文件或本次预检结果表述为 `VERIFIED`。
