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

## 预检状态与探针门禁

- `PlatformMemoryMapLib`：缺少 XBL/ABL 交接前动态内存图。运行期 Linux 内存资源不能代替固件交接时的可用内存图。
- `ACPI/DSDT.aml`：`PROBE_UNVERIFIED`。缺少 NP05J 专属依据；不生成占位表或借用其他机型内容。
- `firmware_extract.patched_dxe_sha256`：`PROBE_UNVERIFIED`，保持空对象；没有经 NP05J Post-ABL 审查的补丁结果哈希。
- `firmware_extract.android_dtb_sha256`：`PROBE_UNVERIFIED`，保持 `null`。运行时 `androidboot.dtb_idx=5` 只提供候选索引；尚未证明它对应 `vendor_boot_b.img` 中解析出的 entry 5。活动 FDT 哈希也不能替代 stock base DTB 哈希。

默认运行 `scripts/build_np05j_firmware.sh` 仍对上述三项执行严格预检。显式传入 `--probe-unverified` 只放开这三项的必需值/文件存在门禁，并在输出中逐项标为 `PROBE_UNVERIFIED`；不写入 DSDT、DTB、补丁、哈希或内存地址，也不改动现有 profile 值。若 profile 已提供哈希，格式校验仍执行。`verify.dxe_binary_patches`、`verify.memory_map_checks`、`PlatformMemoryMapLib` 及其他 overlay 文件门禁仍保持严格。`extract_dxe.py` 的补丁/哈希校验和构建后的 `verify_rebuilt_images.py` 也没有放宽。

当前 `verify.dxe_binary_patches` 仍为空、`verify.memory_map_checks` 未配置；overlay 也缺少 `PcdsFixedAtBuild.dsc.inc`、NP05J Linux DTB、`PlatformConfigurationMapLib` 与 `PlatformMemoryMapLib` 文件。这些门禁不受探针选项影响，尤其不补造任何内存图，因此当前预检仍会停止在构建派发之前。本次仅记录探针改动，不运行构建、不临时引导、不刷写、不触发云端流程。
