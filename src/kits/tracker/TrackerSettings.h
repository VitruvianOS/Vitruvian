/*
Open Tracker License

Terms and Conditions

Copyright (c) 1991-2000, Be Incorporated. All rights reserved.

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
of the Software, and to permit persons to whom the Software is furnished to do
so, subject to the following conditions:

The above copyright notice and this permission notice applies to all licensees
and shall be included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF TITLE, MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
BE INCORPORATED BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN
AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF, OR IN CONNECTION
WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

Except as contained in this notice, the name of Be Incorporated shall not be
used in advertising or otherwise to promote the sale, use or other dealings in
this Software without prior written authorization from Be Incorporated.

Tracker(TM), Be(R), BeOS(R), and BeIA(TM) are trademarks or registered trademarks
of Be Incorporated in the United States and other countries. Other brand product
names are registered trademarks or trademarks of their respective holders.
All rights reserved.
*/
#ifndef _TRACKER_SETTINGS_H
#define _TRACKER_SETTINGS_H


#include "Utilities.h"
#include "Settings.h"


namespace BPrivate {

enum FormatSeparator {
	kNoSeparator,
	kSpaceSeparator,
	kMinusSeparator,
	kSlashSeparator,
	kBackslashSeparator,
	kDotSeparator,
	kSeparatorsEnd
};

enum DateOrder {
	kYMDFormat,
	kDMYFormat,
	kMDYFormat,
	kDateFormatEnd
};


class TrackerSettings {
public:
	TrackerSettings();

	//TTrackerState* Settings() const { return fSettings; }
	void SaveSettings(bool onlyIfNonDefault = true) const;

	bool ShowDisksIcon() const;
	void SetShowDisksIcon(bool) const;
	bool DesktopFilePanelRoot() const;
	void SetDesktopFilePanelRoot(bool) const;
	bool MountVolumesOntoDesktop() const;
	void SetMountVolumesOntoDesktop(bool) const;
	bool MountSharedVolumesOntoDesktop() const;
	void SetMountSharedVolumesOntoDesktop(bool) const;
	bool SnapToGrid() const;
	void SetSnapToGrid(bool) const;
	bool EjectWhenUnmounting() const;
	void SetEjectWhenUnmounting(bool) const;

	bool ShowVolumeSpaceBar() const;
	void SetShowVolumeSpaceBar(bool) const;
	rgb_color UsedSpaceColor() const;
	void SetUsedSpaceColor(rgb_color color) const;
	rgb_color FreeSpaceColor() const;
	void SetFreeSpaceColor(rgb_color color) const;
	rgb_color WarningSpaceColor() const;
	void SetWarningSpaceColor(rgb_color color) const;

	bool ShowFullPathInTitleBar() const;
	void SetShowFullPathInTitleBar(bool) const;
	bool SortFolderNamesFirst() const;
	void SetSortFolderNamesFirst(bool) const;
	bool HideDotFiles() const;
	void SetHideDotFiles(bool hide) const;
	bool TypeAheadFiltering() const;
	void SetTypeAheadFiltering(bool enabled) const;
	bool GenerateImageThumbnails() const;
	void SetGenerateImageThumbnails(bool enabled) const;

	bool ShowSelectionWhenInactive() const;
	void SetShowSelectionWhenInactive(bool) const;
	bool TransparentSelection() const;
	void SetTransparentSelection(bool) const;

	bool SingleWindowBrowse() const;
	void SetSingleWindowBrowse(bool) const;
	bool ShowNavigator() const;
	void SetShowNavigator(bool) const;

	void RecentCounts(int32* applications, int32* documents,
		int32* folders);
	void SetRecentApplicationsCount(int32) const;
	void SetRecentDocumentsCount(int32) const;
	void SetRecentFoldersCount(int32) const;

	FormatSeparator TimeFormatSeparator();
	void SetTimeFormatSeparator(FormatSeparator);
	DateOrder DateOrderFormat();
	void SetDateOrderFormat(DateOrder);
	bool ClockIs24Hr();
	void SetClockTo24Hr(bool);

private:
	//TTrackerState* fSettings;
};

} // namespace BPrivate


#endif	// _TRACKER_SETTINGS_H
