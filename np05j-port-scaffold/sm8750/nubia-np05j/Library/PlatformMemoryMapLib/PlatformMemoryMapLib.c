#include <Library/BaseLib.h>
#include <Library/PlatformMemoryMapLib.h>

/*
 * 11.0.17 xbl_config.elf 包含 7 份有效 FDT，其中 2 份的根 compatible 为 qcom,pakala。
 * 此计数和根标识用于选择来源。区域类型、地址和属性需要逐项核实。
 * 11.0.17 原厂 DTB 的 non_secure_display_region 申请 200 MiB，并带 reusable 属性。
 * 原厂 DTBO 的 splash_region 声明 43 MiB 预留空间。
 * TODO<NP05J 原厂 GOP 帧缓冲描述及 UEFI 显示内存资源> 核对 Display Reserved 的映射。
 * TODO<NP05J 同槽原厂 xbl_config 的资源描述及运行态内存图> 核对区域起点与长度。
 * TODO<NP05J 原厂资源描述符及 PakalaPkg 头文件> 核对资源类型和映射属性。
 * TODO<PakalaPkg 内存图消费者定义> 核对表项顺序与结束项。
 */
ARM_MEMORY_REGION_DESCRIPTOR_EX *
GetPlatformMemoryMap (
  VOID
  )
{
#error TODO<NP05J 原厂资源描述及运行态内存图>
}
