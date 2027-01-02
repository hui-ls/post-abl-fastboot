#include <Library/BaseLib.h>
#include <Library/PlatformConfigurationMapLib.h>

/*
 * 11.0.17 xbl_config.elf 中两份 Pakala FDT 的根 model 与 compatible 均为 qcom,pakala。
 * model 是 FDT 字符串属性，compatible 是包含单项的 FDT 字符串列表。
 * TODO<NP05J 原厂平台配置描述符> 补齐库所需的键和值。
 * TODO<PakalaPkg 配置图消费者和 NP05J 配置表> 核对值类型、单位及结束项。
 */
CONFIGURATION_DESCRIPTOR_EX *
GetPlatformConfigurationMap (
  VOID
  )
{
#error TODO<NP05J 原厂平台配置表>
}
