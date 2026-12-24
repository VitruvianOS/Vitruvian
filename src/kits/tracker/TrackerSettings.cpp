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


#include "TrackerSettings.h"

#include <Debug.h>

#include "Tracker.h"
#include "TrackerDefaults.h"
#include "WidgetAttributeText.h"


#define RGBTOHEX(c) ((c.alpha << 24) | (c.red << 16) | (c.green << 8) | (c.blue))


class TTrackerState : public Settings {
public:
	static TTrackerState* Get();
	void Release();

	void LoadSettingsIfNeeded();
	void SaveSettings(bool onlyIfNonDefault = true);

	TTrackerState();
	~TTrackerState();

private:
	friend class BPrivate::TrackerSettings;

	static void InitIfNeeded();
	TTrackerState(const TTrackerState&);

	BooleanValueSetting* fShowDisksIcon;
	BooleanValueSetting* fMountVolumesOntoDesktop;
	BooleanValueSetting* fDesktopFilePanelRoot;
	BooleanValueSetting* fMountSharedVolumesOntoDesktop;
	BooleanValueSetting* fSnapToGrid;
	BooleanValueSetting* fEjectWhenUnmounting;

	BooleanValueSetting* fShowFullPathInTitleBar;
	BooleanValueSetting* fSingleWindowBrowse;
	BooleanValueSetting* fShowNavigator;
	BooleanValueSetting* fShowSelectionWhenInactive;
	BooleanValueSetting* fTransparentSelection;
	BooleanValueSetting* fSortFolderNamesFirst;
	BooleanValueSetting* fHideDotFiles;
	BooleanValueSetting* fTypeAheadFiltering;
	BooleanValueSetting* fGenerateImageThumbnails;

	ScalarValueSetting* fRecentApplicationsCount;
	ScalarValueSetting* fRecentDocumentsCount;
	ScalarValueSetting* fRecentFoldersCount;

	BooleanValueSetting* fShowVolumeSpaceBar;
	HexScalarValueSetting* fUsedSpaceColor;
	HexScalarValueSetting* fFreeSpaceColor;
	HexScalarValueSetting* fWarningSpaceColor;

	Benaphore fInitLock;
	bool fInited;
	bool fSettingsLoaded;

	int32 fUseCounter;

	typedef Settings _inherited;
};


static TTrackerState gTrackerState;


rgb_color ValueToColor(int32 value)
{
	rgb_color color;
	color.alpha = static_cast<uchar>((value >> 24L) & 0xff);
	color.red = static_cast<uchar>((value >> 16L) & 0xff);
	color.green = static_cast<uchar>((value >> 8L) & 0xff);
	color.blue = static_cast<uchar>(value & 0xff);

	return color;
}


int32 ColorToValue(rgb_color color)
{
	return color.alpha << 24L | color.red << 16L | color.green << 8L
		| color.blue;
}


//	#pragma mark - TTrackerState


TTrackerState::TTrackerState()
	:
	Settings("TrackerSettings", "Tracker"),
	fShowDisksIcon(NULL),
	fMountVolumesOntoDesktop(NULL),
	fDesktopFilePanelRoot(NULL),
	fMountSharedVolumesOntoDesktop(NULL),
	fSnapToGrid(NULL),
	fEjectWhenUnmounting(NULL),
	fShowFullPathInTitleBar(NULL),
	fSingleWindowBrowse(NULL),
	fShowNavigator(NULL),
	fShowSelectionWhenInactive(NULL),
	fTransparentSelection(NULL),
	fSortFolderNamesFirst(NULL),
	fHideDotFiles(NULL),
	fTypeAheadFiltering(NULL),
	fGenerateImageThumbnails(NULL),
	fRecentApplicationsCount(NULL),
	fRecentDocumentsCount(NULL),
	fRecentFoldersCount(NULL),
	fShowVolumeSpaceBar(NULL),
	fUsedSpaceColor(NULL),
	fFreeSpaceColor(NULL),
	fWarningSpaceColor(NULL),
	fInited(false),
	fSettingsLoaded(false)
{
}


TTrackerState::TTrackerState(const TTrackerState&)
	:
	Settings("", ""),
	fShowDisksIcon(NULL),
	fMountVolumesOntoDesktop(NULL),
	fDesktopFilePanelRoot(NULL),
	fMountSharedVolumesOntoDesktop(NULL),
	fSnapToGrid(NULL),
	fEjectWhenUnmounting(NULL),
	fShowFullPathInTitleBar(NULL),
	fSingleWindowBrowse(NULL),
	fShowNavigator(NULL),
	fShowSelectionWhenInactive(NULL),
	fTransparentSelection(NULL),
	fSortFolderNamesFirst(NULL),
	fHideDotFiles(NULL),
	fTypeAheadFiltering(NULL),
	fGenerateImageThumbnails(NULL),
	fRecentApplicationsCount(NULL),
	fRecentDocumentsCount(NULL),
	fRecentFoldersCount(NULL),
	fShowVolumeSpaceBar(NULL),
	fUsedSpaceColor(NULL),
	fFreeSpaceColor(NULL),
	fWarningSpaceColor(NULL),
	fInited(false),
	fSettingsLoaded(false)
{
	// Placeholder copy constructor to prevent others from accidentally using
	// the default copy constructor.  Note, the DEBUGGER call is for the off
	// chance that a TTrackerState method (or friend) tries to make a copy.
	DEBUGGER("Don't make a copy of this!");
}


TTrackerState::~TTrackerState()
{
}


void
TTrackerState::SaveSettings(bool onlyIfNonDefault)
{
	if (fSettingsLoaded)
		_inherited::SaveSettings(onlyIfNonDefault);
}


void
TTrackerState::LoadSettingsIfNeeded()
{
	if (fSettingsLoaded)
		return;

	// Set default settings before reading from disk

	Add(fShowDisksIcon = new BooleanValueSetting("ShowDisksIcon", kDefaultShowDisksIcon));
	Add(fMountVolumesOntoDesktop
		= new BooleanValueSetting("MountVolumesOntoDesktop", kDefaultMountVolumesOntoDesktop));
	Add(fMountSharedVolumesOntoDesktop = new BooleanValueSetting(
		"MountSharedVolumesOntoDesktop", kDefaultMountSharedVolumesOntoDesktop));
	Add(fSnapToGrid = new BooleanValueSetting("SnapToGrid", kDefaultSnapToGrid));
	Add(fEjectWhenUnmounting
		= new BooleanValueSetting("EjectWhenUnmounting", kDefaultEjectWhenUnmounting));

	Add(fDesktopFilePanelRoot // deprecated
		= new BooleanValueSetting("DesktopFilePanelRoot", kDefaultDesktopFilePanelRoot));
	Add(fShowSelectionWhenInactive // deprecated
		= new BooleanValueSetting("ShowSelectionWhenInactive", kDefaultShowSelectionWhenInactive));

	Add(fShowFullPathInTitleBar
		= new BooleanValueSetting("ShowFullPathInTitleBar", kDefaultShowFullPathInTitleBar));
	Add(fSingleWindowBrowse
		= new BooleanValueSetting("SingleWindowBrowse", kDefaultSingleWindowBrowse));
	Add(fShowNavigator = new BooleanValueSetting("ShowNavigator", kDefaultShowNavigator));
	Add(fTransparentSelection
		= new BooleanValueSetting("TransparentSelection", kDefaultTransparentSelection));
	Add(fSortFolderNamesFirst
		= new BooleanValueSetting("SortFolderNamesFirst", kDefaultSortFolderNamesFirst));
	Add(fHideDotFiles = new BooleanValueSetting("HideDotFiles", kDefaultHideDotFiles));
	Add(fTypeAheadFiltering
		= new BooleanValueSetting("TypeAheadFiltering", kDefaultTypeAheadFiltering));
	Add(fGenerateImageThumbnails
		= new BooleanValueSetting("GenerateImageThumbnails", kDefaultGenerateImageThumbnails));

	Add(fRecentApplicationsCount
		= new ScalarValueSetting("RecentApplications", kDefaultRecentApplications, "", ""));
	Add(fRecentDocumentsCount
		= new ScalarValueSetting("RecentDocuments", kDefaultRecentDocuments, "", ""));
	Add(fRecentFoldersCount
		= new ScalarValueSetting("RecentFolders", kDefaultRecentFolders, "", ""));

	Add(fShowVolumeSpaceBar
		= new BooleanValueSetting("ShowVolumeSpaceBar", kDefaultShowVolumeSpaceBar));
	Add(fUsedSpaceColor
		= new HexScalarValueSetting("UsedSpaceColor", RGBTOHEX(kDefaultUsedSpaceColor), "", ""));
	Add(fFreeSpaceColor
		= new HexScalarValueSetting("FreeSpaceColor", RGBTOHEX(kDefaultFreeSpaceColor), "", ""));
	Add(fWarningSpaceColor
		= new HexScalarValueSetting("WarningSpaceColor", RGBTOHEX(kDefaultWarningSpaceColor),
			"", ""));

	TryReadingSettings();

	NameAttributeText::SetSortFolderNamesFirst(
		fSortFolderNamesFirst->Value());
	RealNameAttributeText::SetSortFolderNamesFirst(
		fSortFolderNamesFirst->Value());

	fSettingsLoaded = true;
}


//	#pragma mark - TrackerSettings


TrackerSettings::TrackerSettings()
{
	gTrackerState.LoadSettingsIfNeeded();
}


void
TrackerSettings::SaveSettings(bool onlyIfNonDefault) const
{
	gTrackerState.SaveSettings(onlyIfNonDefault);
}


bool
TrackerSettings::ShowDisksIcon() const
{
	return gTrackerState.fShowDisksIcon->Value();
}


void
TrackerSettings::SetShowDisksIcon(bool enabled) const
{
	gTrackerState.fShowDisksIcon->SetValue(enabled);
	gTrackerState.fMountVolumesOntoDesktop->SetValue(!enabled);
}


bool
TrackerSettings::DesktopFilePanelRoot() const
{
	return gTrackerState.fDesktopFilePanelRoot->Value();
}


void
TrackerSettings::SetDesktopFilePanelRoot(bool enabled) const
{
	gTrackerState.fDesktopFilePanelRoot->SetValue(enabled);
}


bool
TrackerSettings::MountVolumesOntoDesktop() const
{
	return gTrackerState.fMountVolumesOntoDesktop->Value();
}


void
TrackerSettings::SetMountVolumesOntoDesktop(bool enabled) const
{
	gTrackerState.fShowDisksIcon->SetValue(!enabled);
	gTrackerState.fMountVolumesOntoDesktop->SetValue(enabled);
}


bool
TrackerSettings::MountSharedVolumesOntoDesktop() const
{
	return gTrackerState.fMountSharedVolumesOntoDesktop->Value();
}


void
TrackerSettings::SetMountSharedVolumesOntoDesktop(bool enabled) const
{
	gTrackerState.fMountSharedVolumesOntoDesktop->SetValue(enabled);
}


bool
TrackerSettings::SnapToGrid() const
{
	return gTrackerState.fSnapToGrid->Value();
}


void
TrackerSettings::SetSnapToGrid(bool enabled) const
{
	gTrackerState.fSnapToGrid->SetValue(enabled);
}


bool
TrackerSettings::EjectWhenUnmounting() const
{
	return gTrackerState.fEjectWhenUnmounting->Value();
}


void
TrackerSettings::SetEjectWhenUnmounting(bool enabled) const
{
	gTrackerState.fEjectWhenUnmounting->SetValue(enabled);
}


bool
TrackerSettings::ShowVolumeSpaceBar() const
{
	return gTrackerState.fShowVolumeSpaceBar->Value();
}


void
TrackerSettings::SetShowVolumeSpaceBar(bool enabled) const
{
	gTrackerState.fShowVolumeSpaceBar->SetValue(enabled);
}


rgb_color
TrackerSettings::UsedSpaceColor() const
{
	return ValueToColor(gTrackerState.fUsedSpaceColor->Value());
}


void
TrackerSettings::SetUsedSpaceColor(rgb_color color) const
{
	gTrackerState.fUsedSpaceColor->ValueChanged(ColorToValue(color));
}


rgb_color
TrackerSettings::FreeSpaceColor() const
{
	return ValueToColor(gTrackerState.fFreeSpaceColor->Value());
}


void
TrackerSettings::SetFreeSpaceColor(rgb_color color) const
{
	gTrackerState.fFreeSpaceColor->ValueChanged(ColorToValue(color));
}


rgb_color
TrackerSettings::WarningSpaceColor() const
{
	return ValueToColor(gTrackerState.fWarningSpaceColor->Value());
}


void
TrackerSettings::SetWarningSpaceColor(rgb_color color) const
{
	gTrackerState.fWarningSpaceColor->ValueChanged(ColorToValue(color));
}


bool
TrackerSettings::ShowFullPathInTitleBar() const
{
	return gTrackerState.fShowFullPathInTitleBar->Value();
}


void
TrackerSettings::SetShowFullPathInTitleBar(bool enabled) const
{
	gTrackerState.fShowFullPathInTitleBar->SetValue(enabled);
}


bool
TrackerSettings::SortFolderNamesFirst() const
{
	return gTrackerState.fSortFolderNamesFirst->Value();
}


void
TrackerSettings::SetSortFolderNamesFirst(bool enabled) const
{
	gTrackerState.fSortFolderNamesFirst->SetValue(enabled);
	NameAttributeText::SetSortFolderNamesFirst(enabled);
	RealNameAttributeText::SetSortFolderNamesFirst(enabled);
}


bool
TrackerSettings::HideDotFiles() const
{
	return gTrackerState.fHideDotFiles->Value();
}


void
TrackerSettings::SetHideDotFiles(bool hide) const
{
	gTrackerState.fHideDotFiles->SetValue(hide);
}


bool
TrackerSettings::TypeAheadFiltering() const
{
	return gTrackerState.fTypeAheadFiltering->Value();
}


void
TrackerSettings::SetTypeAheadFiltering(bool enabled) const
{
	gTrackerState.fTypeAheadFiltering->SetValue(enabled);
}


bool
TrackerSettings::GenerateImageThumbnails() const
{
	return gTrackerState.fGenerateImageThumbnails->Value();
}


void
TrackerSettings::SetGenerateImageThumbnails(bool enabled) const
{
	gTrackerState.fGenerateImageThumbnails->SetValue(enabled);
}


bool
TrackerSettings::ShowSelectionWhenInactive() const
{
	return gTrackerState.fShowSelectionWhenInactive->Value();
}


void
TrackerSettings::SetShowSelectionWhenInactive(bool enabled) const
{
	gTrackerState.fShowSelectionWhenInactive->SetValue(enabled);
}


bool
TrackerSettings::TransparentSelection() const
{
	return gTrackerState.fTransparentSelection->Value();
}


void
TrackerSettings::SetTransparentSelection(bool enabled) const
{
	gTrackerState.fTransparentSelection->SetValue(enabled);
}


bool
TrackerSettings::SingleWindowBrowse() const
{
	return gTrackerState.fSingleWindowBrowse->Value();
}


void
TrackerSettings::SetSingleWindowBrowse(bool enabled) const
{
	gTrackerState.fSingleWindowBrowse->SetValue(enabled);
}


bool
TrackerSettings::ShowNavigator() const
{
	return gTrackerState.fShowNavigator->Value();
}


void
TrackerSettings::SetShowNavigator(bool enabled) const
{
	gTrackerState.fShowNavigator->SetValue(enabled);
}


void
TrackerSettings::RecentCounts(int32* applications, int32* documents,
	int32* folders)
{
	if (applications != NULL)
		*applications = gTrackerState.fRecentApplicationsCount->Value();

	if (documents != NULL)
		*documents = gTrackerState.fRecentDocumentsCount->Value();

	if (folders != NULL)
		*folders = gTrackerState.fRecentFoldersCount->Value();
}


void
TrackerSettings::SetRecentApplicationsCount(int32 count) const
{
	gTrackerState.fRecentApplicationsCount->ValueChanged(count);
}


void
TrackerSettings::SetRecentDocumentsCount(int32 count) const
{
	gTrackerState.fRecentDocumentsCount->ValueChanged(count);
}


void
TrackerSettings::SetRecentFoldersCount(int32 count) const
{
	gTrackerState.fRecentFoldersCount->ValueChanged(count);
}
