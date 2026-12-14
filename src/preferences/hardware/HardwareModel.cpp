/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#include "HardwareModel.h"

#include <Catalog.h>


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "DeviceCategory"


namespace Hardware {


DeviceRecord::DeviceRecord()
	:
	hasOfNode(false),
	hasDriver(false)
{
}


MachineInfo::MachineInfo()
{
}


const char*
CategoryLabel(DeviceCategory category)
{
	switch (category) {
		case kCategoryPci:
			return B_TRANSLATE_MARK("PCI / PCIe");
		case kCategoryUsb:
			return B_TRANSLATE_MARK("USB");
		case kCategoryThunderbolt:
			return B_TRANSLATE_MARK("Thunderbolt");
		case kCategoryNvme:
			return B_TRANSLATE_MARK("NVMe");
		case kCategoryDisks:
			return B_TRANSLATE_MARK("Disks");
		case kCategoryInput:
			return B_TRANSLATE_MARK("Input");
		case kCategorySound:
			return B_TRANSLATE_MARK("Sound");
		case kCategoryDisplay:
			return B_TRANSLATE_MARK("Display");
		case kCategoryNetwork:
			return B_TRANSLATE_MARK("Network");
		case kCategoryBluetooth:
			return B_TRANSLATE_MARK("Bluetooth");
		case kCategoryCamera:
			return B_TRANSLATE_MARK("Cameras");
		case kCategoryPower:
			return B_TRANSLATE_MARK("Power");
		case kCategoryAcpi:
			return B_TRANSLATE_MARK("ACPI");
		case kCategoryPlatform:
			return B_TRANSLATE_MARK("Platform");
		case kCategoryI2c:
			return B_TRANSLATE_MARK("I2C");
		case kCategorySpi:
			return B_TRANSLATE_MARK("SPI");
		case kCategoryGpio:
			return B_TRANSLATE_MARK("GPIO");
		case kCategoryPwm:
			return B_TRANSLATE_MARK("PWM");
		case kCategoryRegulator:
			return B_TRANSLATE_MARK("Regulators");
		case kCategoryClock:
			return B_TRANSLATE_MARK("Clocks");
		case kCategoryThermal:
			return B_TRANSLATE_MARK("Thermal");
		case kCategorySensor:
			return B_TRANSLATE_MARK("Sensors");
		case kCategoryMmc:
			return B_TRANSLATE_MARK("MMC / SDIO");
		case kCategoryPanel:
			return B_TRANSLATE_MARK("Panels / Backlight");
		case kCategoryTouchscreen:
			return B_TRANSLATE_MARK("Touchscreens");
		case kCategoryModem:
			return B_TRANSLATE_MARK("Modems");
		case kCategoryRemoteProc:
			return B_TRANSLATE_MARK("Remote processors");
		default:
			return B_TRANSLATE_MARK("Other");
	}
}


}	// namespace Hardware
