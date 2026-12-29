/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef _FILESYSTEM_VIEW_H
#define _FILESYSTEM_VIEW_H


#include <String.h>
#include <View.h>

#include "FsCapabilityTable.h"


class BButton;
class BListItem;
class BOutlineListView;
class BTextView;
class IndexesView;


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
			void				_ShowVolume(BListItem* item);
			void				_ClearOptions();
			void				_BuildReason(const char* reason);
			void				_BuildOptionControls(
									const FsCapability* capability);
			void				_BuildSubvolumeList();
			void				_Apply();
			void				_Defaults();
			void				_Revert();
			void				_SetStatus(const char* text);
			void				_SetBusy(bool busy);
			void				_UpdateButtons();
			bool				_IsDirty() const;
			BString				_ControlValue(int32 index) const;
			void				_SetControlValue(int32 index,
									const BString& value);
			BString				_OptionString() const;
	static	status_t			_HelperThread(void* data);

			BOutlineListView*	fVolumeList;
			BView*				fOptionView;
			IndexesView*		fIndexes;
			BTextView*			fName;
			BTextView*			fDetails;
			BTextView*			fStatus;
			BButton*			fDefaultsButton;
			BButton*			fRevertButton;
			BButton*			fApplyButton;

			struct OptionControl {
				const FsOption*	option;
				BView*			view;
				BString			initial;
			};
			OptionControl		fControls[24];
			int32				fControlCount;

			BString				fDevice;
			BString				fMountPoint;
			BString				fFsType;
			BString				fCurrentOptions;
			dev_t				fDeviceID;
			bool				fEditable;
			bool				fBusy;
};


#endif	// _FILESYSTEM_VIEW_H
