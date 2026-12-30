#include <Library/BaseLib.h>
#include <Library/PlatformConfigurationMapLib.h>

/*
 * Values are from the NP05J same-slot xbl_config_b.img main UEFI FDT
 * (/sw/uefi/int_param). Post-ABL policy disables the three stock-enabled
 * concurrency/display-thread settings below.
 */
static CONFIGURATION_DESCRIPTOR_EX gDeviceConfigurationDescriptorEx[] = {
    {"AllowNonPersistentVarsInRetail", 0x1},
    {"DDRInfoNotifyFlag", 0x0},
    {"DRAM_CLK_PERIOD_ADDR", 0x240BA050},
    {"DetectRetailUserAttentionHotkey", 0x0},
    {"DetectRetailUserAttentionHotkeyCode", 0x17},
    {"DloadCookieAddr", 0x01FD9000},
    {"DloadCookieValue", 0x10},
    {"EarlyInitCoreCnt", 0x2},
    {"EnableACPIFallback", 0x0},
    {"EnableDisplayImageFv", 0x0},
    {"EnableDisplayThread", 0x0},
    {"EnableLogFsSyncInRetail", 0x0},
    {"EnableMultiCoreFvDecompression", 0x0},
    {"EnableMultiThreading", 0x0},
    {"EnableSDHCSwitch", 0x1},
    {"EnableShell", 0x1},
    {"EnableUefiSecAppDebugLogDump", 0x0},
    {"EnableUfsIOC", 0x1},
    {"EnableVariablePolicyEngine", 0x0},
    {"IsFunctionalCoreCountToOverrideFlag", 0x0},
    {"MaxCoreCount", 0x8},
    {"MaxCount", 0x28},
    {"MaxLogFileSize", 0x400000},
    {"NumActiveCores", 0x8},
    {"NumCpus", 0x8},
    {"PilSubsysDbgCookieAddr", 0x146806DC},
    {"PilSubsysDbgCookieVal", 0x53444247},
    {"PwrBtnShutdownFlag", 0x0},
    {"Sdc1GpioConfigOff", 0xA00},
    {"Sdc1GpioConfigOn", 0x1E92},
    {"Sdc2GpioConfigOff", 0xA00},
    {"Sdc2GpioConfigOn", 0x1E92},
    {"SecPagePoolCount", 0x800},
    {"SecurityFlag", 0xC4},
    {"SharedIMEMBaseAddr", 0x14680000},
    {"ShmBridgememSize", 0xA00000},
    {"SkipDBISetup", 0x0},
    {"StrMaxCount", 0xA},
    {"USBHS1_Config", 0x0},
    {"UefiMemUseThreshold", 0xE1},
    {"UfsSmmuConfigForOtherBootDev", 0x1},
    {"UsbFnIoRevNum", 0x00010001},
    {"Terminator", 0xFFFFFFFF}
};

CONFIGURATION_DESCRIPTOR_EX *GetPlatformConfigurationMap()
{
    return gDeviceConfigurationDescriptorEx;
}
