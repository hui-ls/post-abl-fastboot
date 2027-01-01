# 努比亚 NP05J 读回基线与提取状态

[返回 README](../../README.md) | [新设备适配完整指南](new-device-guide.md)

## NP05J 移植草案变更清单

### DXE_TRIAL：PrePi 之后的验证

按设备所有者记录，Actions #11 / `80d8352` 的 `UNVERIFIED_TRIAL` 经原厂 ABL 启动后，屏幕显示 `MemoryPeim=Success; halted before DXE`；恢复原厂 `boot_b` 后已进入系统。该结果验证的是旧包的 PrePi 观察点，下面原有 `UNVERIFIED_TRIAL` 命令、路径和矩阵仅作历史记录。

下一版使用同一 `unverified_trial` 构建输入，独立产出 `DXE_TRIAL` artifact，详见[云端验收](../build-and-flashing.md#np05j-dxe_trial-手动-dispatch-与验收)。保留旧包内存裁剪和 `2400×1504` 显示配置。为保持保留区边界，`RamPartitionDxe` 本轮不调度；FV HOB 地址跟随 NP05J 的 `PcdFvBaseAddress`。保留 NP05J 基线中的 `DisplayDxe`、`ButtonsDxe`、`UsbPwrCtrlDxe`、`UsbfnDwc3Dxe`、`UsbConfigDxe` 和 `NubiaBoardDxe`，不移植其他机型的触控或 GPIO 映射。

Actions #12 / `abc587e` 的 DXE_TRIAL 实机发生指令取址异常；随后已恢复原厂 `boot_b` 并正常启动（设备所有者记录）。#12 的内嵌 FD 与独立 FD 一致，`DxeCore` 的 AArch64 PE32+ 入口 RVA 为 `0x1244`。旧 PrePi 声明堆顶为 DXE 栈，却用 SEC 的当前栈跳转。后续试验改为在校验内层 FV 和实际入口后，切换到已保留的堆顶栈。运行时异常的具体来源尚未定位：当前记录中的 PC 和 ELR 不一致，缺少完整寄存器和加载地址。

[Actions #23](https://github.com/hui-ls/post-abl-fastboot/actions/runs/53138595688) / `aafc215` 实机记录（设备所有者回报）：到达 `4/4 before CoreDispatcher` 后触发 EL1 Synchronous Exception（`ESR=0x86000006`、`ELR=0`、`FAR=0`、`CTX SP=0xA764C880`）；约 30 秒后 warm reset，进入 ZTE MemoryDump Mode。DXE 栈残留 `+753C`、`+75EC`、`+76E8`、`+958C`、`+20A90`、`+20B70` 仅作记录。该次镜像 SHA-256 为 `cfe08b3d43a0e4e9516b5410cc1c6281fe76027dca10c826087dc72c034be0f4`。

[Actions #24](https://github.com/hui-ls/post-abl-fastboot/actions/runs/53142672601) / `e1b9567` 实机记录（设备所有者回报）：四个进度点均到达，`LAST` 的 START 和 DONE 均为 `n=0`。`HW ESR=0x86000006`、`CTX ESR=0x86000006`、`CTX SP=0x00000000A764C880`、`HANDLER SP=0x0000000000FAC390`，约 5 秒后 warm reset。异常发生在首条 START 发布前；现有 `LAST` 无法区分尚未进入调度器、队列处理途中，还是已经进入加载器包装函数但尚未发布 START。

下一轮在 `CoreDispatcher` 中覆盖记录四步：`DISP_ENTER`（函数体的首条操作）、`QUEUE_CHECK`（开始检查已排程队列）、`QUEUE_READY`（队列非空，进入处理循环）、`PRE_START_IMAGE`（调用驱动前，尚未读取调用参数）。正常调度不打印这些步骤；EL1 异常时输出 `DISP_LAST=…`，`NONE` 表示还没有发布任何一步。

原有 `LAST=START(n=… guid=… base=… entry=… sp=…) DONE(n=… status=… sp=…)` 继续记录最近一次驱动调用。`guid` 是固件卷文件 GUID，`base` 和 `entry` 来自加载器（不可获取时为 0）；`sp` 是调用前或返回后的栈指针。`n=0` 表示该类记录尚未发布。START 的 `n` 大于 DONE 表示最近一次调用尚未记录返回；同一非零 `n` 表示调用已返回，`status` 保留原始 `EFI_STATUS`。驱动内部自行发起的 `StartImage` 不单独计数。

保留 `DXE_TRIAL` 标识、原有 `getvar`、PrePi 交接标记、`ELR`、`ESR`、`FAR`、`HANDLER SP`、`LR`、`CTX SP` 和一般异常后的 5 秒 warm reset 停留。记录无需 map 或 `.debug`。

分阶段记录实际观察：

1. 黄色 `NP05J DXE_TRIAL: MemoryPeim=Success`，随后出现 `NP05J DXE_TRIAL: loading DXE core (FV=…)` 和 `NP05J DXE_TRIAL: DXE base=… entry=… stack=…`。记录 `DxeMain` 入口、向量安装、内存就绪、`CoreDispatcher` 调用前的四个进度点。若发生异常，记录最后可见的进度点及下方的单屏快照。
2. 屏幕出现 PABL-FB Fastboot 菜单，音量键能移动选中项。触控没有 NP05J 映射证据，不作为本轮通过条件。
3. USB 枚举为 Fastboot（预期 VID:PID `18D1:D00D`）；同一序列号的 `getvar pabl-fb-device` 返回 `sm8750/nubia-np05j`，`getvar pabl-fb-trial` 返回 `DXE_TRIAL`。USB 命令仅接受 `getvar`；菜单仅允许导航和查看只读面板。闭源 DXE 的运行时副作用仍未验证。

任一阶段缺失时记录最后可见信号；`build_ready=false`，不将云端构建成功视为实机验证。

#### 单屏异常快照

黄色快照从现有底部三分之一的首行开始。`2400×1504` 下，该区可容纳 200 列、21 行；快照含复位提示最多 20 行、最宽 167 列，最后一次换行留一行余量。START/DONE 分两行，最长单次输出为 229 字节（不含终止 NUL），低于 `ExcPrint` 的 256 字节缓冲区。DXE 库初始化时从加载器 HOB 缓存本轮 `DXE_CORE` 和 `STACK_HOB`，异常里不再查 HOB。只有状态槽归属 DxeCore 时才显示其 `DISP_LAST` 和 START/DONE；其他情况显示 `DISP_LAST=UNAVAILABLE`。

`STACK=128 DXE` / `STACK=128 OLD` 从 `CTX SP` 取 128 字节。要求 SP 以 16 字节对齐、整个窗口落在同一可信栈区间，且 EL1 的 Stage 1 读探测确认每个覆盖页为恒等映射的正常回写内存。否则显示 `STACK=UNAVAILABLE`，寄存器仍完整输出。每行 `+00` / `+20` / `+40` / `+60` 按地址递增显示 32 字节，8 字节分组便于按小端解码。

录像核对：

1. 连续录下交接基址、最后一个进度点和复位前的整屏。记录试验 IMG 的 SHA-256；仅以同一次重启前编号相同的 `SNAP=… BEGIN` / `SNAP=… END` 为完整快照。
2. 用 `CTX` 的 `SPSR` 和 `SP` 对比预期栈 HOB `[0xC3BC0000, 0xC3C00000)` 与旧栈 `[0xA760D000, 0xA764D000)`；`HANDLER SP` 单独记录。结合 `VBAR`、本轮 `DXE_CORE` 和 `DISP_SLOT` 核对报告与状态槽的归属。
3. 对照 `X29`、`X30` 与栈中按小端解码的返回地址候选。使用当轮 IMG 的最终 PE 重算调用点和返回点，再加同次加载基址；落在代码段的栈值只作线索。
4. 若仍缺同次页表，标注“页表未定性”并封存录像、IMG 哈希和快照。下一步（须单独授权）：回刷原厂 `boot_b`（LUN4）后封存试验。

草案基线固定为 `np05j-exp-e4c @ 1257f4c5b0145aa8d7335302ffd467c30918fd3d`。以下是按 `lenovo-tb522.json` 的声明式区块整理的审阅清单，不代表 NP05J 已具备构建或试机条件。所有未完成项均标为 `DRAFT_UNVERIFIED / TODO`；不从 TB522 填入机型专属地址、PCD、OEM 能力或 DXE 补丁值。

| 草案范围 | 本次处理 | 未关闭项 / 禁止推断 |
| --- | --- | --- |
| `config/devices/sm8750/nubia-np05j.json` | 保留 `bootshim`、`bootimg`、`oem_profile`、`firmware_extract`、`verify` 的设备档案结构；为缺证据项登记显式 gate。 | `0xE4C00000` / 4 MiB 仍只是 BootShim 候选；`PcdSystemMemorySize`、完整 PCD、`memory_map_checks`、OEM 能力均不补造。 |
| `PcdsFixedAtBuild.dsc.inc` | 保留读回面板 XML 支持的 `2400x1504`；仅显式 `UNVERIFIED_TRIAL` 注入未验证的 `PcdSystemMemorySize` 候选。 | NP05J overlay 的严格/默认路径不赋值该 PCD；任何上游默认也不构成机型证据，试验候选不关闭 `DRAFT_UNVERIFIED / TODO` gate。 |
| `PlatformMemoryMapLib.c` | 保留从 NP05J `xbl_config_b.img` 主 UEFI FDT 读取的静态 XBL 条目；其中 `Display_Reserved` `0xFC800000/0x02B00000` 确实出现在 NP05J 读回件中，并非以 TB522 数据代填。 | 静态 XBL 图不是 ABL 交接图；E4C 候选及任何可回收/可用范围仍需 ABL 交接证据。没有证据时不新增 `Kernel Log` 或 `memory_map_checks`。 |
| DXE / APRIORI | 保留从 NP05J `_b` UEFI 整理出的候选清单及已配置的相对顺序；继续按策略省略 `GlinkDxe`、`QRKSDxe`。 | `verify.dxe_binary_patches`、补丁后 SHA-256 和 `.reloc` 审查均保持空/未完成；不复制 TB522 或其他 SM8750 机型的偏移。 |
| Android DTB / 固件 Linux FDT / DSDT | 不新增二进制占位文件。 | Android FDT 选择、`bootimg.intermediate_dtb` 与哈希待证；`linux-np05j.dtb` 必须是独立固件 FDT 输入；DSDT 来源或是否可用 36 字节开源桩都待确认。三项均为 `DRAFT_UNVERIFIED / TODO`。 |

`run #8` FD 的静态盘点（SHA-256 `ba8b3f641b9ffe0772c58a80a8558c33775a8f886cb23aa3dd5c9caa75590ea6`）显示 96 个唯一 APRIORI GUID，配置要求的 DXE 相对顺序匹配；这只支持该 FD 的封装/顺序检查，不关闭上述内存、DTB、DSDT 或 DXE 补丁 gate。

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

- `DRAFT_UNVERIFIED / TODO`：`verify.dxe_binary_patches` 和 `firmware_extract.patched_dxe_sha256` 保持空值。当前 seed stamp 记录 `patched_dxe_count=0`；读回的原厂 DXE 本身不能证明 Post-ABL 补丁偏移、期望字节或打补丁后的哈希，`.reloc` 冲突也尚未审查。
- `DRAFT_UNVERIFIED / TODO`：主 UEFI FDT 给出静态 XBL 布局，例如 `DXE_Heap` `[0xB90C0000,0xD65C0000)`、`RamConsole` `[0xE4A00000,0xE4C00000)`、原厂 `UEFI_FD` `[0xA7000000,0xA7400000)`。同一读回件还列出 `Display_Reserved` `[0xFC800000,0xFF300000)`；该数字与 TB522 相同，但来源是 NP05J 自己的静态 XBL FDT，不代表 ABL 交接时的动态可用图。配置中的候选 FD 窗口从 `0xE4C00000` 开始，恰好接在 `RamConsole` 之后，仍未被证明可用。Linux `/proc/iomem` 也不是该交接时刻的内存图。`verify.memory_map_checks` 继续未配置，且不推定 `"Kernel Log"` 区域。
- `DRAFT_UNVERIFIED / TODO`：`DeviceTreeBlob/Linux/linux-np05j.dtb` 是严格构建的独立固件 FDT 输入：`Pakala.fdf` 引入 `PakalaPkg/Include/FDT.inc`，后者将 `linux-$(FDT)` 作为 freeform 加入 FV；平台构建脚本为 NP05J 生成 `np05j.dtb` 名称。它不同于 `vendor_boot_b.img` 中供 Android 内核使用的 FDT；没有证据把某个未确认的 Android FDT 直接替代为该固件输入。
- `DRAFT_UNVERIFIED / TODO`：`PcdsFixedAtBuild.dsc.inc` 尚缺少完整、可追溯的 NP05J PCD 集；NP05J overlay 的严格/默认路径不赋值 `PcdSystemMemorySize`，任何上游默认也不是机型证据。仅隔离试验会临时注入候选，不以其他机型数据补齐，也不视为证据。
- `DRAFT_UNVERIFIED / TODO`：`ACPI/DSDT.aml` 没有 NP05J 专属来源，也未确认可采用 36 字节开源桩，当前不提供占位表。

### CmdDbDxe 协议安装更正与 UFSDxe 复位/EBS 回调对照

- 更正：`CmdDbDxe.efi` 中目标 GUID 的小端字节只在 `.data` RVA/raw `0x6058` 出现一次，但该常量实际参与协议 Producer 路径，不能判作未使用数据：`0x1438–0x1464` 将该 GUID（`x1`）、Handle 槽 `0x6160`（`x0`）、接口 `0x6098`（`x2`）和空终止参数（`x3=0`）传给 `gBS+0x148` 的间接尾调用，即 `InstallMultipleProtocolInterfaces`。`gBS` 从 `EFI_SYSTEM_TABLE+0x60` 保存到全局 RVA `0x6180`；前置 helper `0x254C` 返回零才走安装路径，否则返回 `EFI_UNSUPPORTED`。这确认了 CmdDbDxe 的静态 Producer 路径，不证明运行时安装成功；调用是间接 `br x4`，不是直接 `bl`。
- UFSDxe 的 ExitBootServices Group 回调 `0x3C98` 由 `CreateEventEx@0x4A9C` 注册。RVA `0x225A8` 的一次性标志只保护八项 LUN 同步循环，不保护其后的 `OsTypeString` 和设备模式路径。
- 回调在 `0x3D28` 查询 `OsTypeString`，再由 `0x86CC` 与字面量 `"WP"`（RVA `0x1B9A8`）做区分大小写的精确比较。查询 helper 的返回状态没有被调用方检查；本地缓冲区预先清零，查询未就绪且未写入时会以空字符串继续比较。恰好等于 `"WP"` 时跳过该处的模式调用；否则调用 `0xB220(arg=3)`，仅当其返回零时再调用 `0xB19C(arg=1)`。错误分支记录状态；该 EBS 路径没有显式检查接口指针是否为空。
- 复位包装路径 `0x3F1C` 先调用 `0x3C98`，之后若接口指针非空，会不受 `OsTypeString` 精确匹配 `"WP"` 结果门控地再次调用 `0xB220(arg=3)`；成功后转到 `0xAF2C`（`x0=0, w1=0`）。因此复位路径可能连续尝试两次 `0xB220`；这只是静态风险，未证明实机触发或调用成功。

### 小米 SM8750 适配写法的参考边界

`xiaomi-haotian`、`xiaomi-xuanyuan` 及 `docs/adaptation/xiaomi.md` 仅作结构与校验方式参考：设备级 `PlatformMemoryMapLib` / `memory_map_checks` 记录内存区间与保留区边界；`verify.dxe_binary_patches` 与 `firmware_extract.patched_dxe_sha256` 成对登记；Android FDT 经 `bootimg.intermediate_dtb` 管理，固件 Linux FDT 与 ACPI/DSDT 则作为不同输入分层组织。此对照不提供 NP05J 的机型证据或可移用数据。

不得将小米静态内存图、保留区/交接窗口、DTB/FDT、DSDT、`OemPlatformLibXiaomi` 或其 `oem_profile` 能力值、BootImg OS 元数据、DXE 补丁偏移/字节/哈希用于 NP05J；仅可参考上述目录组织与校验模式。

以下七项继续保持 `DRAFT_UNVERIFIED / TODO`，整体仍为 NO-GO：ABL 交接内存图、`PcdSystemMemorySize`、运行态 `androidboot.dtb_idx=5` 与 vendor_boot FDT 条目的映射、独立 `DeviceTreeBlob/Linux/linux-np05j.dtb`、NP05J `ACPI/DSDT.aml` 来源或开源桩依据、NP05J `oem_profile`、BootImg OS version / OS patch level 元数据。本节不关闭或放宽任何 gate，`build_ready` 继续为 `false`。

默认严格预检保持不变；`build_ready` 仍为 `false`。独立 `--unverified-trial` 仅为 NP05J 试错构建提供另一条显式路径：它不修改设备状态，不把缺失证据伪装成 `VERIFIED`；仅对该目标省略 DSDT 与 Linux 固件 DTB 两个 FDF 成员，要求其余实际构建输入在本地存在，并跳过完整严格镜像 verifier。trial preflight 将尚未建立的 DXE patch/hash、Android DTB identity 与 ABL memory-map 检查明确留作未验证，不合成证据。DSDT/DTB 不生成替代文件。

试验模式只在构建期注入 `PcdSystemMemorySize` 候选，默认 `0x300000000`（12 GiB）；现有共享 `PcdSystemMemoryBase` 为 `0x80000000`。可用 `--system-memory-size` 临时调整，不写入设备 JSON。它是便于试错的名义容量，不是经 ABL 交接图确认的 NP05J DRAM 容量。Linux live-DTB 的 14 段 RAM 区间合计为 `0x2CC0AF000`，不等价于安装容量，也不证明启动时可用。FD 候选 `[0xE4C00000, 0xE5000000)`（4 MiB）不在静态 XBL `/soc/memorymap` 表内；不得把候选当成已验证安全内存。

trial 只运行到 PrePi 中的 `MemoryPeim` 返回；预期标记为 `NP05J UNVERIFIED_TRIAL: MemoryPeim=Success; halted before DXE`。固件在 `PlatformPeim` 和 DXE 调度之前停住，因此不会进入存储驱动或 LinuxLoader 的 GPT、`misc`、`logfs` 写入路径，也不会启动 PABL Fastboot 或 Android。该限制适用于 trial 固件本身；原厂 ABL 行为仍需单独核验。

trial 的 DXE Heap 仅使用 `[0xB90C0000, 0xC3C00000)`。原堆尾 `[0xC3C00000, 0xD65C0000)` 保留且不映射，覆盖 `/proc/iomem` 的 `[0xC3C00000, 0xD4C00000)` 保留区及 live-DTB 的 `hwfence-shmem` `[0xD4E23000, 0xD5100000)`（`no-map`）。`RamConsole` `[0xE4A00000, 0xE4C00000)` 同样保留且不映射。该裁剪只排除已知冲突；剩余堆和 E4C 仍需要 ABL 交接证据，当前不上机。

只读试验预检与试验构建命令：

```bash
bash scripts/build_np05j_firmware.sh --unverified-trial --system-memory-size 0x300000000 --preflight-only
bash scripts/build_np05j_firmware.sh --unverified-trial --system-memory-size 0x300000000
python3 scripts/package_release.py --device-spec sm8750/nubia-np05j --unverified-trial --trial-system-memory-size 0x300000000
```

预检命令不构建；第二条会启动干净构建，完成后只做镜像/FD 存在性与 FD 长度检查，不运行严格镜像验证。试验镜像与 FD 文件名、包目录、日志和 metadata 均含 `UNVERIFIED_TRIAL`；包目录为 `output/dist/sm8750/nubia-np05j/UNVERIFIED_TRIAL/`，打包器拒绝 `update.json`。GitHub Actions 只有显式选中该输入、仅选择 NP05J 且关闭 Draft Release 时才可运行；该 job 不会派发 OTA 模块、Draft Release 或 update sync。任何试验产物都不具备刷写资格；如经人工决定继续，限定为下文的临时 `fastboot boot` 检查。

### UNVERIFIED_TRIAL：离线检索与临时启动

已选取同一 `_b` 采集归档中的 `uefi_b.img`、`abl_b.img`、`live.dtb` 和 `iomem.txt` 到独立本地证据目录；不要将这些固件二进制加入仓库。若已整理好副本，只需将 `$EvidenceDir` 指向该目录并跳过复制步骤。下面的 `$SourceDump` 子路径是假设的解包布局；按本地归档实际位置调整即可，不需要重新抓取 dump。随后校验副本并离线搜索 ASCII/UTF-16 字符串、GUID 文本和已知候选地址：

```powershell
$SourceDump = 'C:\path\to\unpacked\np05j_dump'
$EvidenceDir = 'C:\path\to\np05j-trial-evidence'
New-Item -ItemType Directory -Force -Path $EvidenceDir | Out-Null
# 若 $EvidenceDir 已包含这四个文件，可跳过以下 Copy-Item。
Copy-Item -LiteralPath (Join-Path $SourceDump 'live.dtb') -Destination $EvidenceDir -Force
Copy-Item -LiteralPath (Join-Path $SourceDump 'log\iomem.txt') -Destination $EvidenceDir -Force
Copy-Item -LiteralPath (Join-Path $SourceDump 'part\uefi_b.img') -Destination $EvidenceDir -Force
Copy-Item -LiteralPath (Join-Path $SourceDump 'part\abl_b.img') -Destination $EvidenceDir -Force
Get-FileHash -Algorithm SHA256 -Path @(
    "$EvidenceDir\live.dtb",
    "$EvidenceDir\iomem.txt",
    "$EvidenceDir\uefi_b.img",
    "$EvidenceDir\abl_b.img"
)
$env:NP05J_EVIDENCE = $EvidenceDir
@'
import os, re, struct
from pathlib import Path

root = Path(os.environ["NP05J_EVIDENCE"])
needles = (
    "MemoryMap", "memory map", "MemLabel", "RamPartition", "RamConsole",
    "System RAM", "handoff", "UEFI FD",
)
addresses = (0xA7000000, 0xE4A00000, 0xE4C00000, 0xE5000000)
guid_re = re.compile(rb"(?i)[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}")

def dump_elf_load_segments(data, name):
    if data[:4] != b"\x7fELF" or data[5] != 1:
        print(f"{name}: not a little-endian ELF")
        return
    elf_class = data[4]
    if elf_class == 2:
        header = struct.unpack_from("<HHIQQQIHHHHHH", data, 16)
        phoff, phentsize, phnum = header[4], header[8], header[9]
        ph_format, minimum_size = "<IIQQQQQQ", 56
    elif elf_class == 1:
        header = struct.unpack_from("<HHIIIIIHHHHHH", data, 16)
        phoff, phentsize, phnum = header[4], header[8], header[9]
        ph_format, minimum_size = "<IIIIIIII", 32
    else:
        print(f"{name}: unsupported ELF class {elf_class}")
        return
    if phentsize < minimum_size or phoff + phentsize * phnum > len(data):
        print(f"{name}: invalid program-header table bounds")
        return
    print(f"{name}: ELF{32 if elf_class == 1 else 64} program headers")
    for index in range(phnum):
        off = phoff + index * phentsize
        fields = struct.unpack_from(ph_format, data, off)
        if elf_class == 2:
            p_type, flags, file_off, vaddr, paddr, filesz, memsz, align = fields
        else:
            p_type, file_off, vaddr, paddr, filesz, memsz, flags, align = fields
        print(
            f"  ph[{index}] type=0x{p_type:x} flags=0x{flags:x} "
            f"file=0x{file_off:x}+0x{filesz:x} vaddr=0x{vaddr:x} "
            f"paddr=0x{paddr:x} memsz=0x{memsz:x} align=0x{align:x}"
        )

for name in ("uefi_b.img", "abl_b.img"):
    data = (root / name).read_bytes()
    print(f"\n== {name}: {len(data)} bytes ==")
    dump_elf_load_segments(data, name)
    for word in needles:
        for encoding in ("ascii", "utf-16le"):
            pattern = word.encode(encoding)
            start = 0
            while (offset := data.find(pattern, start)) >= 0:
                print(f"string {word!r} ({encoding}) @ 0x{offset:x}")
                start = offset + 1
    for width, fmt in ((4, "<I"), (8, "<Q")):
        for address in addresses:
            pattern = struct.pack(fmt, address)
            start = 0
            while (offset := data.find(pattern, start)) >= 0:
                print(f"raw {width * 8}-bit 0x{address:x} @ 0x{offset:x}")
                start = offset + 1
    for match in guid_re.finditer(data):
        print(f"GUID text {match.group().decode('ascii')} @ 0x{match.start():x}")
'@ | python -
```

本次留存副本 SHA-256：`uefi_b.img` `44b3d5d81040ed5f48ab80abb185d53d4f1cd80f12241089fef45b18d65b307c`；`abl_b.img` `78623b690b6b31ed9dcda161acb7d815efde9a95db32cb60f4929f4e006fbe73`；`live.dtb` `69edf3859bebadae0fff86b057cc8634a75c9b1f97c5b41bdbbc50c4486c9c4b`；`iomem.txt` `27f8fef4b2a24acd675de20f98a04a89bcf440163ac34e899b556444d9d88aea`。

这些只是二进制中的字节/字符串命中位置，不是内存描述符解析结果，也不证明某个区间在 ABL handoff 时可用。保留输出偏移与文件 SHA-256；不要把 XBL 静态表或候选地址当作运行时结论。

当前仅验收构建产物。以后若单独批准试跑，仅考虑原厂 bootloader Fastboot 的临时 `fastboot boot`；先核对设备、原厂模式、解锁状态和 `_b` 槽，并将启动文件绑定到已审核的 commit 和镜像 SHA-256。旧 trial 镜像不具备 PrePi 停止限制，不得复用。试跑预期停在上述 PrePi 标记；无法看到标记时不得判为通过，也不应期待设备自动重启或出现新的 Fastboot USB 接口。

## CI、试跑与恢复通道

### 云端 `UNVERIFIED_TRIAL` 验收（不依赖本地 YAML 解析器）

GitHub Actions 会在服务端解析 `.github/workflows/build.yml`；本机无需安装 YAML parser。dispatch 前必须确认 GitHub 上已有 `np05j-exp-e4c-trial` ref，Actions 页面选中该 ref 后的 dispatch 表单确实接受 `unverified_trial` 与 `sync_update_json` 输入，并且私有 firmware seed 与 `FW_SEED_GH_TOKEN` 可用。截至本次记录，trial 分支尚未推送、没有对应远端 ref；本地缓存的 `origin/main` workflow 也未声明 `unverified_trial` 输入。本轮不推送、不触发 workflow；若 Actions 不接受该输入，则停止，不改 `origin/main`，也不退回普通构建：

```bash
gh auth status
gh repo view --json nameWithOwner
gh workflow run build.yml \
  --ref np05j-exp-e4c-trial \
  -f devices=sm8750/nubia-np05j \
  -f unverified_trial=true \
  -f create_draft_release=false \
  -f sync_update_json=false
gh run list --workflow build.yml --branch np05j-exp-e4c-trial --limit 5
```

从输出中人工选定本次 `RUN_ID`，确认 workflow dispatch 的 ref、commit 和结论；不要把失败、取消或其他 ref 的产物作为试跑镜像：

```powershell
$RunId = '<RUN_ID>'
$Run = gh run view $RunId --json status,conclusion,event,headBranch,headSha,jobs,url | ConvertFrom-Json
$Run | Select-Object status, conclusion, event, headBranch, headSha, url
$Run.jobs | Select-Object name, conclusion | Format-Table
if ($Run.status -ne 'completed' -or $Run.conclusion -ne 'success' -or
    $Run.event -ne 'workflow_dispatch' -or $Run.headBranch -ne 'np05j-exp-e4c-trial') {
    throw 'Run status/ref/event mismatch; do not use its artifact'
}
$PrepareJobs = @($Run.jobs | Where-Object name -eq 'Resolve Target Device Matrix')
$BuildJobs = @($Run.jobs | Where-Object name -like 'Build sm8750/nubia-np05j*')
$ModuleJobs = @($Run.jobs | Where-Object name -eq 'Build Android OTA Bridge Module')
$ReleaseJobs = @($Run.jobs | Where-Object name -eq 'Tag & Publish Draft Release')
if ($PrepareJobs.Count -ne 1 -or $PrepareJobs[0].conclusion -ne 'success' -or
    $BuildJobs.Count -ne 1 -or $BuildJobs[0].conclusion -ne 'success' -or
    $ModuleJobs.Count -ne 1 -or $ModuleJobs[0].conclusion -ne 'skipped' -or
    $ReleaseJobs.Count -ne 1 -or $ReleaseJobs[0].conclusion -ne 'skipped') {
    throw 'Unexpected job matrix; do not use the artifact'
}

$ArtifactName = "pabl-fb-sm8750-nubia-np05j-$($Run.headSha)-UNVERIFIED_TRIAL"
$ArtifactDir = Join-Path $PWD 'np05j-trial-artifact'
if (Test-Path -LiteralPath $ArtifactDir) { throw 'Choose a new empty artifact directory to avoid stale files' }
gh run download $RunId --name $ArtifactName --dir $ArtifactDir
$TrialMarker = @(Get-ChildItem -LiteralPath $ArtifactDir -Recurse -File -Filter 'UNVERIFIED_TRIAL.txt')
if ($TrialMarker.Count -ne 1) { throw 'Expected exactly one UNVERIFIED_TRIAL artifact directory' }
$TrialDir = $TrialMarker[0].DirectoryName
$Images = @(Get-ChildItem -LiteralPath $TrialDir -File -Filter 'PABL-FB_NP05J_*_UNVERIFIED_TRIAL.img')
if ($Images.Count -ne 1) { throw 'Expected exactly one marked NP05J trial image' }
if (@(Get-ChildItem -LiteralPath $ArtifactDir -Recurse -File -Filter 'update.json').Count -ne 0) {
    throw 'Unexpected update.json in trial artifact'
}
if (@(Get-ChildItem -LiteralPath $ArtifactDir -Recurse -File -Filter 'pabl_ota_bridge.zip').Count -ne 0) {
    throw 'Unexpected OTA module in trial artifact'
}
$MetaEnv = Get-Content -LiteralPath (Join-Path $TrialDir 'BUILD_META.env') -Raw
foreach ($Required in @('BUILD_STATUS=UNVERIFIED_TRIAL','BUILD_READY=0','STRICT_IMAGE_VERIFICATION=SKIPPED','RELEASE_ELIGIBLE=0')) {
    if ($MetaEnv -notmatch [regex]::Escape($Required)) { throw "Missing metadata: $Required" }
}
Get-Content -LiteralPath (Join-Path $TrialDir 'UNVERIFIED_TRIAL.txt')
Get-FileHash -LiteralPath $Images[0].FullName -Algorithm SHA256
$Archives = @(Get-ChildItem -LiteralPath $TrialDir -File -Filter '*_intermediates.zip')
if ($Archives.Count -ne 1) { throw 'Expected exactly one trial intermediates archive' }
@'
import json, sys, zipfile
with zipfile.ZipFile(sys.argv[1]) as archive:
    meta = json.loads(archive.read("build_meta.json"))
    assert "verification_report.json" not in archive.namelist()
assert meta["artifact_status"] == "UNVERIFIED_TRIAL"
assert meta["build_ready"] is False
assert meta["strict_image_verification"] == "SKIPPED"
assert meta["release_eligible"] is False
assert meta["trial_system_memory_size_candidate"] == "0x300000000"
assert meta["omitted_fdf_members"] == ["NP05J DSDT.aml", "NP05J Linux firmware DTB"]
assert meta["trial_uefi_fd_candidate"] == {
    "base": "0xE4C00000", "size": "0x00400000",
    "end_exclusive": "0xE5000000", "status": "UNVERIFIED_TRIAL"
}
print("UNVERIFIED_TRIAL metadata OK; not VERIFIED or release eligible")
'@ | python - $Archives[0].FullName
if ($LASTEXITCODE -ne 0) { throw 'Trial archive metadata check failed' }
```

通过标准：`prepare` 与 NP05J trial build 成功；run 的 `Build Android OTA Bridge Module` 和 `Tag & Publish Draft Release` 均为 `skipped`；artifact 名称、单个镜像、marker、metadata 与 omission 列表全部匹配；没有 `update.json` 或 OTA ZIP。`draft-release` 被跳过且输入 `sync_update_json=false`，所以不得创建 tag/Release 或同步更新文件。任何条件不符、run 失败/取消、artifact 缺失或 metadata 不一致，立即停止并保留 `RUN_ID` 与日志；不要启动镜像，也不要通过放宽输入重跑。这里的成功只表示隔离 CI 路径通过，不表示镜像已验证或可安全启动。

### 试跑与救援通道矩阵

以下通道不可互换：bootloader Fastboot、Android 用户空间 `fastbootd` 与 Qualcomm 9008/EDL 是不同运行环境。此矩阵不授权分区写入，也不提供写入命令。

| 档位 / 镜像类型 | 适用前提与核验 | 通过标准 | 卡死 / 掉线时立即动作 |
| --- | --- | --- | --- |
| 内存试跑：带 `UNVERIFIED_TRIAL` 标记的 PrePi 诊断镜像 | 当前不上机。另行批准后只考虑原厂 bootloader Fastboot 的 `fastboot boot`；先核对 `PQ84P01 / SM8750`、当前 `_b` 槽、解锁状态和镜像 SHA-256，并确认硬件复位方式。 | 记录 `MemoryPeim` 状态和停机标记；恢复后确认原厂 `_b`。未观察到成功标记记为失败或不确定；看到标记也不能据此认定 E4C 安全。 | 主机报错、身份/槽位不明或未见预期标记时停止，不转去写入通道。采用事先确认的硬件复位方式返回原厂，重新核对 `_b`；若不能恢复，停止实验并转授权维修流程。 |
| `fastbootd`：明确由用户空间托管的动态 / 逻辑分区镜像 | 仅当设备文档和分区元数据确认目标是该逻辑/动态分区时考虑；只读确认 `fastboot getvar is-userspace` 返回 `yes`，并核对分区类型/容量、当前槽及镜像版本。与本次 `_b` 基线有关的槽位必须一致；不因 bootloader Fastboot 能识别设备就假定它能管理该分区。此试验不进行写入。 | 只有模式、分区映射、槽位、镜像和同基线备份全部吻合，才算通过“准入核验”；这不等于写入通过。若变量不支持、分区不明或目标不是用户空间托管分区，结论为 NO-GO。 | 任一核验项不一致或操作中掉线，停止后续操作，不试 `_a`、不切槽、不用另一镜像重试。保留日志；仅按已核验的厂商恢复流程回到原槽。若无法进入两种 Fastboot 环境，才评估 9008 救援。 |
| 9008 / EDL：救砖所需的原厂或同次读回分区镜像 | 仅限设备已变砖或无法进入 bootloader Fastboot 与 `fastbootd`。必须有匹配 `PQ84P01 / SM8750` 的授权 programmer、同一基线的分区/LUN 映射与所需 XML，并逐项对照备份 SHA-256。当前 15 个 `_b` 读回文件及哈希见下方“刷前 / 9008 回退核对单”；另需核对实际使用的 programmer、`rawprogram0.xml`–`rawprogram5.xml` 及相关 patch XML 的来源与哈希。`np05j-live-collect-20261231-215213` 的 11 个已校验镜像不能自动视为完整救援集，禁止与其他采集批次拼用。 | 只有救援介质、设备型号、LUN/分区映射、槽位与全部输入哈希一致，且授权流程完成后重新读回的结果匹配对应 manifest，才算恢复通过；最终还需确认原厂 `_b` 可启动。`readbackverify="false"` 不是校验通过的证据。 | programmer / XML / LUN 不匹配、缺哈希、Firehose 报错或传输中断时立即停止后续写入，不换 programmer、不换映射、不混批次。若传输仍在进行，不要盲目拔线或反复断电；保存日志并交由授权维修流程处理。 |

当前记录仅支持以下基线事实：快照 `np05j-live-collect-20261231-215213` 的 11 个分区镜像 SHA-256 已核验；`_b` 静态 27 条 XBL 区间与 `PlatformMemoryMapLib.c` 一致；E4C 候选地址在本次镜像原始字节搜索中未命中。最后一项不是内存可用性证明，静态 XBL 表也不是 ABL 运行时交接图。

9008 备份清单对应下方 15 项：`abl_b.img`、`boot_b.img`、`init_boot_b.img`、`uefi_b.img`、`vendor_boot_b.img`、`xbl_b.img`、`xbl_config_b.img`、`dtbo_b.img`、`vbmeta_b.img`、`vbmeta_system_b.img`、`pvmfw_b.img`、`gpt_main4.bin`、`devcfg_b.img`、`tz_b.img`、`aop_b.img`。逐项核对文件名、长度和 SHA-256；`rawprogram0.xml`–`rawprogram5.xml`、所需 patch XML 与授权 programmer 也必须来自已确认的同一救援包并单独记录来源/哈希。只读检查示例：

```powershell
$BackupDir = 'C:\path\to\verified\np05j-b-backup'
$RequiredFiles = @(
    'abl_b.img','boot_b.img','init_boot_b.img','uefi_b.img','vendor_boot_b.img',
    'xbl_b.img','xbl_config_b.img','dtbo_b.img','vbmeta_b.img','vbmeta_system_b.img',
    'pvmfw_b.img','gpt_main4.bin','devcfg_b.img','tz_b.img','aop_b.img'
)
$Paths = @($RequiredFiles | ForEach-Object { Join-Path $BackupDir $_ })
if (@($Paths | Where-Object { -not (Test-Path -LiteralPath $_ -PathType Leaf) }).Count -ne 0) {
    throw 'Incomplete rescue backup set'
}
Get-FileHash -Algorithm SHA256 -Path $Paths | Format-Table Path, Hash
```

### 单次内存 / E4C 试跑记录模板

每次只记录一次启动尝试。设备序列号只留在用户本地操作记录，不写入仓库；不要要求 HOB 或 `EFI_RAMPARTITION_PROTOCOL` 才能填写此表。

| 记录项 | 本次观察 |
| --- | --- |
| UTC 时间 / 试跑编号 / operator | `<填写>` |
| 设备型号 / SoC / 当前槽（试跑前、试跑后） | `PQ84P01 / SM8750 / <填写>` |
| 输入快照 / manifest 路径与 SHA-256 | `np05j-live-collect-20261231-215213 / <填写>` |
| trial 分支 HEAD / artifact 镜像 SHA-256 | `<填写>` |
| 通道 | `bootloader fastboot + fastboot boot` / `<其他仅填写已授权通道>` |
| `PcdSystemMemorySize` 候选 | `0x300000000`；构建期候选，不代表实测 DRAM 容量 |
| live-DTB `/memory` 区间和 | `0x2CC0AF000`；与 PCD 候选并列记录，不等同于 ABL handoff 可用内存 |
| 启动阶段与现象 | `<屏幕 / 串口或现有日志 / 错误码；记录原始观察，不推断安全性>` |
| E4C 候选 `[0xE4C00000, 0xE5000000)` | `<是否与已知静态区间冲突 / 观察到的症状 / 原始字节搜索命中；未观察到也填“无”，不能记为安全>` |
| 回退方式 / 从异常到恢复原厂 `_b` 的耗时 | `<填写；若未恢复，明确记录未恢复>` |
| 回退后确认 / 日志与 SHA-256 | `<当前槽、原厂启动结果、日志位置及哈希>` |
| 结论 / 复核人 | `PASS（仅本次预设观察项）` / `FAIL` / `INCONCLUSIVE`；`<填写>` |

若设备卡死、掉线、槽位改变或不能回到原厂 `_b`，立即停止并标记 `FAIL` 或 `INCONCLUSIVE`；不要把不完整日志补写成通过，也不要自动升级到 fastbootd 或 EDL。

### 关键分区禁区

`uefi_b.img`、`xbl_b.img`、`xbl_config_b.img` 与 `abl_b.img` 属于启动链关键输入。本次 `UNVERIFIED_TRIAL` 只允许内存试跑，绝不生成这些分区的一键写入脚本；bootloader Fastboot 与 `fastbootd` 均不是本试验的救砖授权。只有明确处于 9008/EDL 救砖、核实同设备同基线备份哈希、programmer 与 LUN 映射，并按授权服务流程审阅后，才可另行评估救援步骤。本次仍不生成任何分区刷写脚本。

## 刷前 / 9008 回退核对单

来源一致性门禁已解除：设备所有者确认 `D:\3pro\beifen\weihuisuo\np05j-b-backup\` 是 NP05J 同设备、同次读回的完整 `_b` 基线。该结论只解除备份来源不一致这一项；整机状态仍为 NO-GO，`build_ready` 仍为 `false`，不代表内存图、PCD、DXE、FDT 或 DSDT 已验证，也不授权常规构建或刷写。隔离试验与临时引导检查仍须遵守上文 `UNVERIFIED_TRIAL` 边界。

该目录包含以下 15 个分区读回文件，以及 `rawprogram0.xml` 至 `rawprogram5.xml` 六个映射文件。15/15 文件均非空，字节数与同目录 rawprogram XML 对应条目的 `num_partition_sectors × SECTOR_SIZE_IN_BYTES` 一致；头部与结构检查未发现明显损坏。

| 分区文件 | 字节 | SHA-256 | 头部 / 结构检查 | 与旧 `np05j_b_backup/` 比对 |
| --- | ---: | --- | --- | --- |
| `abl_b.img` | 1,048,576 | `78623b690b6b31ed9dcda161acb7d815efde9a95db32cb60f4929f4e006fbe73` | ELF32；程序头表及文件段边界在文件内 | SHA-256 一致 |
| `boot_b.img` | 100,663,296 | `b53d9845ef6e94354cdbeb75a57e6ea8ca0578874212acfba879aa976a157f5d` | `ANDROID!`；v4；载荷边界合理 | SHA-256 一致 |
| `init_boot_b.img` | 8,388,608 | `97f10d95481acec45a7b53aa58b83c487e517ea3548ce81d2e3a331d39a8b54d` | `ANDROID!`；v4；载荷边界合理 | SHA-256 一致 |
| `uefi_b.img` | 5,242,880 | `44b3d5d81040ed5f48ab80abb185d53d4f1cd80f12241089fef45b18d65b307c` | ELF64；程序头表及文件段边界在文件内 | SHA-256 一致 |
| `vendor_boot_b.img` | 100,663,296 | `40530ed4954e390d12189eda7887b89e7cdaa7722d27b20ffd64aae3a819b5a1` | `VNDRBOOT`；v4、4096 页；DTB 区域边界合理 | SHA-256 一致 |
| `xbl_b.img` | 3,670,016 | `99ef8190034e57173cdc2c300377f56d3d62c7f2dab41034acea57d2d27f907e` | ELF32；程序头表及文件段边界在文件内；`e_machine=243` 尚未作格式语义判定 | SHA-256 一致 |
| `xbl_config_b.img` | 524,288 | `b8b6c0635d7341fda80e9bfa5f28209f343c6882489d90e78253344b93ad9b56` | ELF64；程序头表及文件段边界在文件内；`0x8318` 有 FDT magic；`e_machine=1` 尚未作格式语义判定 | SHA-256 一致 |
| `dtbo_b.img` | 25,165,824 | `cca9d2cb5524729aea9e9858cee36e2c35b946f7f38861469c4f5c5ffa1752a4` | DT table 头部有效；37/37 条目边界、FDT magic 与 DTB 长度匹配 | 旧目录无此文件；旧 GeekFlashTool 读回件当前不可访问，不能做历史哈希比对 |
| `vbmeta_b.img` | 65,536 | `34f5ae09d45628f86a653d083824d2eda786c9417744fb4b4e3c182e10d34793` | `AVB0`；auth/aux 区域边界合理 | SHA-256 一致 |
| `vbmeta_system_b.img` | 65,536 | `b600eec0df060d55ac351d887a449c253adfd7c3fc5a9e8fca2ee11725e0c813` | `AVB0`；auth/aux 区域边界合理 | SHA-256 一致 |
| `pvmfw_b.img` | 1,048,576 | `9aa8a053268ede7bc57e60eede05e2b2898d2594ce81546d58a3664ad73af9ee` | `ANDROID!`；v3；载荷边界合理 | 旧目录无此文件 |
| `gpt_main4.bin` | 24,576 | `4485f6e2ce8068465ee36c74ed5f9d8198514949af0879866a6baefdae4fcb20` | MBR 签名有效；GPT 位于 `0x1000`；header 与分区项 CRC 通过（96 项）；无单独 `PrimaryGPT` 文件 | 旧目录无此文件 |
| `devcfg_b.img` | 131,072 | `cb6e8b8517f6aaa8f3bac335ca0e158d6bf6ac31c7a73ee50bec9ea386e566a9` | ELF64；程序头表及文件段边界在文件内 | 旧目录无此文件 |
| `tz_b.img` | 5,242,880 | `ae063a3148317acbf60ea3357e0569df7cdb062aa55cb18fb741b36250a97f34` | ELF64；程序头表及文件段边界在文件内 | 旧目录无此文件 |
| `aop_b.img` | 524,288 | `a8ff888012af99d89b976369e62a17dd6725e5359596bd98e3e38b9d1deb067d` | ELF32；程序头表及文件段边界在文件内；`e_machine=243` 尚未作格式语义判定 | 旧目录无此文件 |

与旧 `np05j_b_backup/` 的 9 个同名文件哈希全部一致：7 个必选分区（除 `dtbo_b` 外）及 `vbmeta_b`、`vbmeta_system_b`。此前记录的 `GeekFlashTool_Readback_*` 目录当前在本机工作区不可访问，因此无法重算旧 `dtbo_b` 的哈希；但完整同次读回基线已由设备所有者确认。六个 rawprogram XML 的 `readbackverify="false"`，它们能佐证分区映射和预期长度，不能替代读回校验或哈希清单。上述 ELF 检查是通用结构检查；`xbl_b`、`xbl_config_b`、`aop_b` 的 `e_machine` 字段尚未用 Qualcomm 专用工具作语义验证。

| 分区 | 必须核对并记录 | 完成 |
| --- | --- | --- |
| `abl_b` | 原始读回文件；设备/槽位；字节数与 SHA-256；至少两份可读副本；与同基线其余分区的对应关系。 | [ ] |
| `boot_b` | 原始读回文件；字节数与 SHA-256；确认不是 `boot_a` 或已改写镜像；回退副本可读。 | [ ] |
| `init_boot_b` | 原始读回文件；字节数与 SHA-256；确认与 `boot_b` 属于同一基线；回退副本可读。 | [ ] |
| `uefi_b` | 原始分区读回文件（不要以规范化后的 `uefi.elf` 代替）；字节数与 SHA-256；回退副本可读。 | [ ] |
| `vendor_boot_b` | 原始读回文件；字节数与 SHA-256；记录 DTB 条目盘点；确认与 `boot_b` / `init_boot_b` 属于同一基线。 | [ ] |
| `xbl_b` | 原始读回文件；字节数与 SHA-256；确认机型、槽位及签名/版本来源；回退副本可读。 | [ ] |
| `xbl_config_b` | 原始读回文件；字节数与 SHA-256；确认与 `xbl_b` 配套；回退副本可读。 | [ ] |
| `dtbo_b` | 原始读回文件；字节数与 SHA-256；确认 DT table 结构及 37 个条目边界；基线来源已由设备所有者确认为同次读回。 | [ ] |

### 写入前门禁

- [ ] 在设备端确认 NP05J 型号/板级身份及当前槽位；将设备序列号仅记在本地操作记录中。
- [ ] 上表八项均完成逐文件读回、长度和 SHA-256 核对；两份副本可独立读取，且所有文件能对应到同一 `_b` 基线。
- [ ] 9008 恢复所需的授权 programmer、机型匹配的分区映射/LUN 与恢复介质已离线核对；不得用其他机型或不同基线的 programmer/分区表替代。
- [ ] `PcdSystemMemorySize`、ABL 交接内存图、Android/Linux FDT、DSDT 来源、DXE 补丁偏移及 `.reloc` 等 gate 均已有可追溯证据和复核记录；当前尚未满足。
- [ ] 当前设备档案仍为 `build_ready: false`；该状态不因试验构建而改变。证据门禁未关闭前，不做常规构建、分区写入或回锁；只有经过单独人工决定，才可按上文 `UNVERIFIED_TRIAL` 条件考虑一次性 `fastboot boot` 检查。

### 9008 回退准备与复核

- [ ] 先确认目标设备、programmer、分区表版本和 LUN 映射完全匹配；任何不匹配或识别不确定时停止写入并重新核对。
- [ ] 9008 所需介质必须按已核验的目标分区/LUN 映射准备；上表八项是写入前核心基线核对，不自动构成完整 EDL 救援集。完整备份参照前述 15 项及其 SHA-256，并核验所用 programmer/XML；恢复顺序只按授权服务流程决定，不在本清单中臆定写入顺序或提供写入命令。
- [ ] 回退后重新读回对应 `_b` 分区，与备份记录中的长度和 SHA-256 逐项比对；不得只凭工具显示“成功”判定恢复完成。
- [ ] 确认槽位与原厂签名启动链状态后，再依设备既有服务流程验证启动；恢复完整性未确认前不回锁、不继续实验。
