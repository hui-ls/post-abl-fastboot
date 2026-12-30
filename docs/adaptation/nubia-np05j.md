# 努比亚 NP05J 读回基线与提取状态

[返回 README](../../README.md) | [新设备适配完整指南](new-device-guide.md)

## 基线身份

设备档案 `config/devices/sm8750/nubia-np05j.json` 将唯一提取基线标识为：

```text
np05j-readback-b-uefi-elf-b8a24ca5f98b8dd1dda40dce44d3427e9f7a2e31870c10c37afd07433ec82be9-vendor-boot-40530ed4954e390d12189eda7887b89e7cdaa7722d27b20ffd64aae3a819b5a1-raw75
```

这是同槽 `_b` 读回身份，不是官方 OTA、线刷包或固件版本号。其组成字段为：

- 规范化后的 UEFI ELF SHA-256：`b8a24ca5f98b8dd1dda40dce44d3427e9f7a2e31870c10c37afd07433ec82be9`
- 同槽 `vendor_boot_b.img` SHA-256：`40530ed4954e390d12189eda7887b89e7cdaa7722d27b20ffd64aae3a819b5a1`
- 预期 RawFiles 数：`75`，即 74 个内层 FV RawFile 和外层 FV 的 `uefiplat.cfg`

`DXE.dsc.inc`、`DXE.inc` 与 `APRIORI.inc` 是从 NP05J `_b` UEFI 读回整理出的候选清单。`GlinkDxe` 和 `QRKSDxe` 虽然存在于原厂 UEFI/APRIORI，候选清单按 Post-ABL 策略排除；这不表示它们在原厂固件中缺失。其余设备专属 DXE 的 Post-ABL 行为仍需审查。

## 本地 seed

seed 名称固定为 `sm8750-nubia-np05j.tar.xz`，本地缓存与待传包位于被 Git 忽略的 `extracted/sm8750/nubia-np05j/`。当前档案未配置 `bootimg.intermediate_dtb`，因此提取器仅验证 UEFI 基线并导出 `uefi.elf` 与自动生成的 `seed_manifest.json`；seed 不含 `stock_dtb.dtb`。归档内的 manifest 记录基线标识及 UEFI 哈希/大小。

虽然 `vendor_boot_sha256` 参与基线标识并保存在设备档案中，但没有启用 DTB 提取时，提取器不会读取或校验 `vendor_boot_b.img`，也不会把该哈希写入提取 stamp 或 seed 内的 manifest。这个 seed 不能替代后续经确认的 Android stock DTB。

本地归档旁的 `seed-notes.md` 记录归档 SHA-256、成员与本次生成状态；它不是归档成员。生成和本地复核不调用私有 seed 发布工具，不需要 `FW_SEED_GH_TOKEN`。

## 证据边界与预检门禁

### `_b` 读回件可直接支持的项目

- `xbl_config_b.img` 的 SHA-256 为 `b8b6c0635d7341fda80e9bfa5f28209f343c6882489d90e78253344b93ad9b56`。其主 UEFI FDT 位于文件偏移 `0x8318`，根节点为 `qcom,pakala`，含 42 个 `/sw/uefi/int_param` 参数。NP05J 的 `PlatformConfigurationMapLib` 按这些读回值建立；为符合仓库的 Post-ABL 策略，将原厂值为 `1` 的 `EnableMultiThreading`、`EnableMultiCoreFvDecompression`、`EnableDisplayThread` 显式设为 `0`。`DloadCookieAddr` 也由此读回为 `0x01FD9000`，档案中增加了对应的构建后字节检查。配置映射的来源不代表动态内存图已验证。
- `Panel_zte_himax_hx8874_9p06_dsc_cmd.xml` 明确给出活动分辨率 `2400x1504`，可支撑分辨率断言；它不能单独支撑完整的 `PcdsFixedAtBuild.dsc.inc`，尤其不能证明设备内存容量和其余平台 PCD。
- `vendor_boot_b.img` 是 v4 头，DTB 区域解析出 10 个串接 FDT。候选序号 `[5]` 的根节点 model 为 `Qualcomm Technologies, Inc. SunP v2 Alt. Thermal Profile SoC`；但该分区头命令行和 bootconfig 中均没有 `dtb_idx`。已有运行态 `androidboot.dtb_idx=5` 观察尚未与这 10 个条目的选择顺序建立可复核的对应关系。若启用 DTB 提取但未指定目标 model，`extract_dxe.py` 会选择第一个 FDT；因此不能据此锁定 NP05J 的 Android DTB 哈希。当前 `bootimg.intermediate_dtb` 也未配置，Android DTB 与下述固件 Linux FDT 是不同输入。`android_dtb_model` 继续为 `null`，`android_dtb_sha256` 继续为 `null`。

### 仍未验证的项目

- `verify.dxe_binary_patches` 和 `firmware_extract.patched_dxe_sha256` 保持空值。当前 seed stamp 记录 `patched_dxe_count=0`；读回的原厂 DXE 本身不能证明 Post-ABL 补丁偏移、期望字节或打补丁后的哈希。
- 主 UEFI FDT 给出静态 XBL 布局，例如 `DXE_Heap` `[0xB90C0000,0xD65C0000)`、`RamConsole` `[0xE4A00000,0xE4C00000)`、原厂 `UEFI_FD` `[0xA7000000,0xA7400000)`。配置中的候选 FD 窗口从 `0xE4C00000` 开始，恰好接在该 `RamConsole` 之后，但未被该静态表证明为 ABL 交接时可用。Linux `/proc/iomem` 也不是该交接时刻的内存图。`verify.memory_map_checks` 继续未配置，且不创建 `PlatformMemoryMapLib` 或推定 `"Kernel Log"` 区域。
- `DeviceTreeBlob/Linux/linux-np05j.dtb` 是严格构建的固件输入：`Pakala.fdf` 引入 `PakalaPkg/Include/FDT.inc`，后者将 `linux-$(FDT)` 作为 freeform 加入 FV；平台构建脚本为 NP05J 生成 `np05j.dtb` 名称。它不同于 `vendor_boot_b.img` 中供 Android 内核使用的 FDT；没有证据把某个未确认的 Android FDT 直接替代为该固件输入。
- `PcdsFixedAtBuild.dsc.inc` 尚缺少完整、可追溯的 NP05J PCD 集；不以其他机型的内存容量、品牌或显示设置补齐。
- `ACPI/DSDT.aml` 没有 NP05J 专属依据，当前不提供占位表。

默认严格预检保持不变。`--probe-unverified` 只在 NP05J 入口中标记/跳过空的 DXE 补丁与内存图声明、缺失的 Android DTB 哈希，以及缺失的 DSDT、PCD、Linux FDT 和 `PlatformMemoryMapLib` 文件门禁；`PlatformConfigurationMapLib` 仍是必需项，并由上述读回参数支持。已提供的哈希仍做格式检查，profile 不会被写入合成哈希、DTB、DSDT 或内存地址。显式探针还会通过独立 FDF 宏省略 `ACPI.inc` 中唯一的 NP05J `DSDT.aml` RAW 成员，以及 `FDT.inc` 中包含 Linux DTB 的整个 freeform；严格构建保留两者，且不生成替代 ACPI 表或 DTB。

只读检查可使用 `bash scripts/build_np05j_firmware.sh --probe-unverified --preflight-only`；`--preflight-only` 会在预检后退出，不派发构建。单独使用 `--probe-unverified` 仍会在预检通过后派发干净构建，因此预检通过不等于镜像可构建或可安全启动。探针省略 DSDT 与 Linux FDT 不代表 ACPI 或 FDT 已验证；其他缺失文件仍可能是 DSC/FDF 实际构建输入。即使探针构建成功，缺少这两项的产物也不得启动或刷写；在补齐可追溯的 NP05J 输入并完成 DXE 审查前，不生成、临时引导或刷写实验镜像。
