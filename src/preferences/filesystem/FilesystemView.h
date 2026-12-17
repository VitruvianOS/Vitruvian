/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef _FILESYSTEM_VIEW_H
#define _FILESYSTEM_VIEW_H


#include <GroupLayout.h>
#include <String.h>
#include <View.h>

#include "FsCapabilityTable.h"


class BButton;
class BColumnListView;
class BMenuField;
class BRow;
class BStringView;
class BView;


class FilesystemView : public BView {
public:
								FilesystemView();
	virtual						~FilesystemView();

	static	FilesystemView*	Create();

	static	BString				CurrentOptions(const char* mountPoint);

			void				SelectMountPoint(const char* mountPoint);

	virtual	void				AttachedToWindow();
	virtual	void				MessageReceived(BMessage* message);

private:
			void				_FillVolumeList();
			void				_ShowVolume(BRow* row);
			void				_ClearOptions();
			void				_BuildReadOnlyPanel();
			void				_BuildNoOptionsPanel(const char* reason);
			void				_BuildOptionControls(
									const FsCapability* capability);
			void				_BuildSubvolumeList();
			void				_Apply();
			void				_SetStatus(const char* text);
			void				_SetControlsEnabled(bool enabled);
			BString				_OptionString() const;
	static	status_t			_HelperThread(void* data);

			BColumnListView*	fVolumeList;
			BView*				fOptionView;
			BGroupLayout*		fSideLayout;
			BStringView*		fSummary;
			BStringView*		fHint;
			BStringView*		fStatus;
			BButton*			fApplyButton;

			struct OptionControl {
				const FsOption*	option;
				BView*			view;
			};
			OptionControl		fControls[24];
			int32				fControlCount;

			BString				fDevice;
			BString				fMountPoint;
			BString				fFsType;
			BString				fCurrentOptions;
			dev_t				fDeviceID;
			bool				fEditable;
};


#endif	// _FILESYSTEM_VIEW_H
