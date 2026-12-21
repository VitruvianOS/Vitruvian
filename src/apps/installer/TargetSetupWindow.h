/*
 * Copyright 2026, Dario Casalinuovo <b.vitruvio@gmail.com>.
 * All rights reserved. Distributed under the terms of the MIT License.
 */
#ifndef TARGET_SETUP_WINDOW_H
#define TARGET_SETUP_WINDOW_H


#include <Messenger.h>
#include <String.h>
#include <Window.h>


class BButton;
class BCheckBox;
class BMenuField;
class BMenuItem;
class BPopUpMenu;
class BTextControl;
class BTextView;


// Builds a partition plan for the Installer; it is applied only after the
// install confirmation.
class TargetSetupWindow : public BWindow {
public:
								TargetSetupWindow(const BMessenger& notify);

	virtual	void				MessageReceived(BMessage* message);

private:
			void				_ScanDisks();
			void				_ScanExistingPartitions();
			// Adds "Upgrade, keep data" to the mode menu when one of the
			// candidate partitions holds an existing install.
			void				_ProbeUpgradeTargets();
			void				_RefreshHomeMenu();
			void				_UpdateControls();
			bool				_BuildPlan(BString& planOut,
									BString& errorOut);
			void				_Apply();

			BMessenger			fNotify;
			BPopUpMenu*			fDiskMenu;
			BMenuField*			fDiskField;
			BPopUpMenu*			fModeMenu;
			BMenuField*			fModeField;
			BPopUpMenu*			fFilesystemMenu;
			BMenuField*			fFilesystemField;
			BPopUpMenu*			fHomeMenu;
			BMenuField*			fHomeField;
			BPopUpMenu*			fHomeActionMenu;
			BMenuField*			fHomeActionField;
			BPopUpMenu*			fHomeFilesystemMenu;
			BMenuField*			fHomeFilesystemField;
			BPopUpMenu*			fTableMenu;
			BMenuField*			fTableField;
			BPopUpMenu*			fExistingMenu;
			BMenuField*			fExistingField;
			BTextControl*		fEspSizeField;
			BCheckBox*			fBiosBootCheck;
			BPopUpMenu*			fSwapMenu;
			BMenuField*			fSwapField;
			BTextControl*		fSwapSizeField;
			BTextView*			fPreview;
			BButton*			fApplyButton;
			BButton*			fCloseButton;

			// The "Upgrade, keep data" mode entry; NULL until the probe
			// finds a partition that already holds an install.
			BMenuItem*			fUpgradeItem;

			// Disk path for the "existing partition" mode's target.
			BString				fExistingDiskPath;
};


#endif // TARGET_SETUP_WINDOW_H
