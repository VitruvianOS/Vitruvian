/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the GPL License.
 */


#include "DrmOutput.h"

#include "DrmHWInterface.h"

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <string>

#include <systemd/sd-bus.h>


// Picks the backlight device: firmware, then platform, then raw.
static bool
find_backlight(std::string& _name)
{
	static std::string cached;
	if (!cached.empty()) {
		_name = cached;
		return true;
	}

	static const char* const kTypes[] = { "firmware", "platform", "raw" };
	int best = 3;
	std::string bestName;

	DIR* dir = opendir("/sys/class/backlight");
	if (dir == NULL)
		return false;
	while (struct dirent* entry = readdir(dir)) {
		if (entry->d_name[0] == '.')
			continue;
		std::string path = std::string("/sys/class/backlight/")
			+ entry->d_name + "/type";
		FILE* file = fopen(path.c_str(), "r");
		if (file == NULL)
			continue;
		char type[32] = "";
		if (fgets(type, sizeof(type), file) != NULL)
			type[strcspn(type, "\n")] = '\0';
		fclose(file);
		for (int i = 0; i < best; i++) {
			if (strcmp(type, kTypes[i]) == 0) {
				best = i;
				bestName = entry->d_name;
				break;
			}
		}
	}
	closedir(dir);

	if (bestName.empty())
		return false;
	cached = bestName;
	_name = cached;
	return true;
}


static bool
read_backlight_value(const std::string& name, const char* file, long* _value)
{
	std::string path = "/sys/class/backlight/" + name + "/" + file;
	FILE* f = fopen(path.c_str(), "r");
	if (f == NULL)
		return false;
	bool ok = fscanf(f, "%ld", _value) == 1;
	fclose(f);
	return ok;
}


DrmOutput::DrmOutput(DrmHWInterface* owner, uint32 connector)
	:
	HWInterface(),
	fOwner(owner),
	fConnector(connector)
{
}


DrmOutput::~DrmOutput()
{
}


status_t
DrmOutput::Shutdown()
{
	return B_OK;
}


status_t
DrmOutput::SetMode(const display_mode& mode)
{
	return fOwner->SetOutputMode(fConnector, mode);
}


void
DrmOutput::GetMode(display_mode* mode)
{
	if (fOwner->GetOutputMode(fConnector, mode) != B_OK)
		memset(mode, 0, sizeof(display_mode));
}


status_t
DrmOutput::GetPreferredMode(display_mode* mode)
{
	return fOwner->GetOutputPreferredMode(fConnector, mode);
}


status_t
DrmOutput::GetDeviceInfo(accelerant_device_info* info)
{
	return fOwner->GetDeviceInfo(info);
}


status_t
DrmOutput::GetMonitorInfo(monitor_info* info)
{
	return fOwner->GetOutputMonitorInfo(fConnector, info);
}


status_t
DrmOutput::GetModeList(display_mode** _modeList, uint32* _count)
{
	return fOwner->GetOutputModeList(fConnector, _modeList, _count);
}


status_t
DrmOutput::GetPixelClockLimits(display_mode* mode, uint32* _low,
	uint32* _high)
{
	display_mode* modeList = NULL;
	uint32 count = 0;
	status_t status = GetModeList(&modeList, &count);
	if (status != B_OK)
		return status;
	if (count == 0) {
		delete[] modeList;
		return B_ERROR;
	}

	uint32 low = modeList[0].timing.pixel_clock;
	uint32 high = low;
	for (uint32 i = 1; i < count; i++) {
		if (modeList[i].timing.pixel_clock < low)
			low = modeList[i].timing.pixel_clock;
		if (modeList[i].timing.pixel_clock > high)
			high = modeList[i].timing.pixel_clock;
	}
	delete[] modeList;

	*_low = low;
	*_high = high;
	return B_OK;
}


status_t
DrmOutput::GetTimingConstraints(display_timing_constraints* constraints)
{
	return B_UNSUPPORTED;
}


status_t
DrmOutput::ProposeMode(display_mode* candidate, const display_mode* low,
	const display_mode* high)
{
	display_mode* modeList = NULL;
	uint32 count = 0;
	status_t status = GetModeList(&modeList, &count);
	if (status != B_OK)
		return status;

	status = DrmHWInterface::ProposeModeFromList(modeList, count, candidate,
		low, high);
	delete[] modeList;
	return status;
}


int32
DrmOutput::PanelOrientation() const
{
	return fOwner->OutputOrientation(fConnector);
}


status_t
DrmOutput::SetPanelOrientation(int32 orientation)
{
	const int32 previous = fOwner->OutputOrientation(fConnector);
	status_t status = fOwner->SetOutputOrientation(fConnector, orientation);
	if (status == B_OK && fOwner->OutputOrientation(fConnector) != previous)
		_NotifyScreenChanged();
	return status;
}


int32
DrmOutput::PanelReflection() const
{
	return fOwner->OutputReflection(fConnector);
}


status_t
DrmOutput::SetPanelReflection(int32 reflection)
{
	return fOwner->SetOutputReflection(fConnector, reflection);
}


sem_id
DrmOutput::RetraceSemaphore()
{
	return B_UNSUPPORTED;
}


status_t
DrmOutput::WaitForRetrace(bigtime_t timeout)
{
	return fOwner->WaitForRetrace(timeout);
}


status_t
DrmOutput::SetDPMSMode(uint32 state)
{
	return fOwner->SetOutputDPMSMode(fConnector, state);
}


uint32
DrmOutput::DPMSMode()
{
	return fOwner->OutputDPMSMode(fConnector);
}


uint32
DrmOutput::DPMSCapabilities()
{
	return fOwner->DPMSCapabilities();
}


status_t
DrmOutput::SetBrightness(float brightness)
{
	std::string name;
	if (!IsInternalPanel() || !find_backlight(name))
		return B_UNSUPPORTED;

	long max;
	if (!read_backlight_value(name, "max_brightness", &max) || max <= 0)
		return B_ERROR;

	long value = lroundf(brightness * max);
	if (value < 0)
		value = 0;
	else if (value > max)
		value = max;

	sd_bus* bus = NULL;
	if (sd_bus_open_system(&bus) < 0)
		return B_ERROR;

	sd_bus_error err = SD_BUS_ERROR_NULL;
	int r = sd_bus_call_method(bus, "org.freedesktop.login1",
		"/org/freedesktop/login1/session/auto",
		"org.freedesktop.login1.Session", "SetBrightness", &err, NULL,
		"ssu", "backlight", name.c_str(), (uint32_t)value);
	sd_bus_error_free(&err);
	sd_bus_unref(bus);
	return r < 0 ? B_ERROR : B_OK;
}


status_t
DrmOutput::GetBrightness(float* brightness)
{
	std::string name;
	if (!IsInternalPanel() || !find_backlight(name))
		return B_UNSUPPORTED;

	long current, max;
	if (!read_backlight_value(name, "brightness", &current)
		|| !read_backlight_value(name, "max_brightness", &max) || max <= 0)
		return B_ERROR;

	*brightness = (float)current / (float)max;
	return B_OK;
}


bool
DrmOutput::IsInternalPanel() const
{
	return fOwner->IsInternalConnector(fConnector);
}


status_t
DrmOutput::GetConnectorName(BString& name)
{
	return fOwner->GetOutputConnectorName(fConnector, name);
}


BPoint
DrmOutput::Origin() const
{
	return fOwner->OutputOrigin(fConnector);
}


status_t
DrmOutput::SetOrigin(BPoint origin)
{
	return fOwner->SetOutputOrigin(fConnector, origin);
}


RenderingBuffer*
DrmOutput::FrontBuffer() const
{
	return fOwner->FrontBuffer();
}


RenderingBuffer*
DrmOutput::BackBuffer() const
{
	return fOwner->BackBuffer();
}


bool
DrmOutput::IsDoubleBuffered() const
{
	return fOwner->IsDoubleBuffered();
}


status_t
DrmOutput::CopyBackToFront(const BRect& frame)
{
	return fOwner->CopyBackToFront(frame);
}


status_t
DrmOutput::CopyBackToFront(const BRegion& region)
{
	return fOwner->CopyBackToFront(region);
}
