/*
 * Copyright 2009-2010, Stephan Aßmus <superstippi@gmx.de>
 * Copyright 2005, Jérôme DUVAL
 * Copyright 2026, Dario Casalinuovo <b.vitruvio@gmail.com>.
 * All rights reserved. Distributed under the terms of the MIT License.
 */
#ifndef INSTALLER_WINDOW_H
#define INSTALLER_WINDOW_H


#include <String.h>
#include <Window.h>


class BBox;
class BButton;
class BCardLayout;
class BCheckBox;
class BMenu;
class BMenuBar;
class BMenuField;
class PartitionMenuItem;
class BMenuItem;
class BPopUpMenu;
class BStatusBar;
class BStringView;
class BTextControl;
class BTextView;
class WorkerThread;


enum InstallStatus {
	kReadyForInstall,
	kInstalling,
	kFinished
};


class InstallerWindow : public BWindow {
public:
								InstallerWindow(bool setupMode = false);
	virtual						~InstallerWindow();

	virtual	void				MessageReceived(BMessage* message);
	virtual	bool				QuitRequested();

private:
			void				_ScanPartitions();
			void				_UpdateControls();
			void				_FinishSetup();
			void				_UpdateAdvancedEnabled();
			void				_UpdatePasswordStatus();
			void				_UpdateOtherOsNote(const BString& output,
									int32 status);
			bool				_ValidateSetup(BString& errorOut);
			BString				_ComposeSetupConf();
			void				_SetCopyEngineCancelSemaphore(sem_id id,
									bool alreadyLocked = false);
			void				_QuitCopyEngine(bool askUser);
			void				_LaunchDriveSetup();
			void				_RebuildBootloaderMenu();
			void				_RebuildHomeMenu(PartitionMenuItem* target,
									bool planned, bool inPlace);
			void				_ClearPlan();
			BString				_ComposeSummary(const char* targetLabel,
									bool inPlace);
			void				_ReadBootloaderChoice();
			void				_ReadSwapChoice();
			void				_UpdateSwapControls();
			int64				_SwapSizeMiB() const;
			bool				_SwapSizeOk() const;

			BMenu*				fDestMenu;
			BMenuField*			fDestMenuField;

			BMenuBar*			fMenuBar;
			BMenu*				fToolsMenu;
			BMenu*				fBootloaderMenu;
			BMenuItem*			fBootloaderSetupItem;
			BPopUpMenu*			fBootloaderChoiceMenu;
			BMenuField*			fBootloaderField;
			BPopUpMenu*			fSwapChoiceMenu;
			BMenuField*			fSwapField;
			BPopUpMenu*			fHomeChoiceMenu;
			BMenuField*			fHomeField;
			BTextControl*		fSwapSizeField;
			BCheckBox*			fNvramCheck;
			BCheckBox*			fKeepSshCheck;
			BCheckBox*			fOtherOsCheck;
			BStringView*		fOtherOsNote;
			BButton*			fLaunchDriveSetupButton;
			BButton*			fTargetSetupButton;

			BTextControl*		fHostnameField;
			BTextControl*		fFullNameField;
			BTextControl*		fUserField;
			BTextControl*		fPasswordField;
			BTextControl*		fConfirmField;
			BCheckBox*			fSudoCheck;
			BCheckBox*			fAutologinCheck;
			BCheckBox*			fAdvancedCheck;
			BTextControl*		fRootPasswordField;
			BTextControl*		fRootConfirmField;
			BStringView*		fPasswordStatus;

			BCardLayout*		fStatusCard;
			BStatusBar*			fProgressBar;
			BButton*			fInstallButton;
			BButton*			fQuitButton;

			bool				fSetupMode;
			InstallStatus		fInstallStatus;

			WorkerThread*		fWorkerThread;
			sem_id				fCopyEngineCancelSemaphore;

			// Partition plan built by the target-setup dialog; applied
			// by the helper only after the final confirmation.
			BString				fPlanText;
			// Devnode of an existing install to upgrade in place; empty
			// for a fresh install. Set together with fPlanText, which
			// only carries the (operation-free) plan the dialog shows.
			BString				fUpgradeTarget;
			// Home partition devnode for the plan; empty: stay on the
			// root filesystem (btrfs @home when the root is btrfs).
			BString				fPlanHome;
			BString				fBootloaderChoice;
			bool				fBootloaderExplicit;
			// "part:<devnode>", "plan", "file" or "none".
			BString				fSwapChoice;
			bool				fSwapExplicit;
			BString				fHomeChoice;
			BString				fSwapFileSizeText;
			BString				fPlanSwapHint;
			int64				fPlanSwapHintMiB;
			int64				fPlanSwapMiB;
};


#endif // INSTALLER_WINDOW_H
