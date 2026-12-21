/*
 * Copyright 2026, Dario Casalinuovo <b.vitruvio@gmail.com>.
 * All rights reserved. Distributed under the terms of the MIT License.
 */

#include "TargetSetupWindow.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>

#include <Alert.h>
#include <Button.h>
#include <Catalog.h>
#include <CheckBox.h>
#include <DiskDevice.h>
#include <DiskDeviceRoster.h>
#include <DiskDeviceVisitor.h>
#include <DiskSystem.h>
#include <LayoutBuilder.h>
#include <Locale.h>
#include <MenuField.h>
#include <MenuItem.h>
#include <Message.h>
#include <Partition.h>
#include <Path.h>
#include <PopUpMenu.h>
#include <StringView.h>
#include <TextControl.h>
#include <TextView.h>

#include "InstallerDefs.h"
#include "ExistingPartitionVisitor.h"
#include "PartitionMenuItem.h"
#include "PartitionPlanBuilder.h"


#define B_TRANSLATION_CONTEXT "TargetSetup"


static const uint32 kMsgModeChanged = 'iTMC';
static const uint32 kMsgTableChanged = 'iBTC';
static const uint32 kMsgHomeChanged = 'iHMC';
static const uint32 kMsgApply = 'iTAP';


// Collects format-candidate partitions for the existing-partition mode.
// excludeDevnode/excludeDisk drop the root target: the partition itself in
// existing mode, every partition on the disk being rebuilt in erase mode.
static const uint32 kMsgDiskChosen = 'iTDC';


TargetSetupWindow::TargetSetupWindow(const BMessenger& notify)
	:
	BWindow(BRect(0, 0, 480, 640), B_TRANSLATE("Set up target"),
		B_TITLED_WINDOW, B_AUTO_UPDATE_SIZE_LIMITS | B_NOT_RESIZABLE
			| B_NOT_ZOOMABLE),
	fNotify(notify),
	fUpgradeItem(NULL)
{
	fDiskMenu = new BPopUpMenu("disks");
	fDiskField = new BMenuField("diskField", B_TRANSLATE("Disk:"),
		fDiskMenu);
	fDiskMenu->SetTargetForItems(this);

	fModeMenu = new BPopUpMenu("modes");
	fModeMenu->AddItem(new BMenuItem(
		B_TRANSLATE("Erase disk, create ESP and root"),
		new BMessage(kMsgModeChanged)));
	fModeMenu->AddItem(new BMenuItem(
		B_TRANSLATE("Format an existing partition"),
		new BMessage(kMsgModeChanged)));
	fModeMenu->ItemAt(0)->SetMarked(true);
	fModeField = new BMenuField("modeField", B_TRANSLATE("Action:"),
		fModeMenu);
	fModeMenu->SetTargetForItems(this);

	fFilesystemMenu = new BPopUpMenu("filesystems");
	fFilesystemMenu->AddItem(new BMenuItem("ext4", NULL));
	fFilesystemMenu->AddItem(new BMenuItem("xfs", NULL));
	fFilesystemMenu->AddItem(new BMenuItem("btrfs", NULL));
	fFilesystemMenu->ItemAt(0)->SetMarked(true);
	fFilesystemField = new BMenuField("fsField",
		B_TRANSLATE("Root filesystem:"), fFilesystemMenu);

	fHomeMenu = new BPopUpMenu("home");
	fHomeMenu->AddItem(new BMenuItem(B_TRANSLATE("None"),
		new BMessage(kMsgHomeChanged)));
	fHomeMenu->ItemAt(0)->SetMarked(true);
	fHomeMenu->SetTargetForItems(this);
	fHomeField = new BMenuField("homeField", B_TRANSLATE("Home:"),
		fHomeMenu);
	fHomeField->SetToolTip(B_TRANSLATE("Put /home on its own partition"));

	fHomeActionMenu = new BPopUpMenu("homeAction");
	fHomeActionMenu->AddItem(new BMenuItem(B_TRANSLATE("Format"),
		new BMessage(kMsgHomeChanged)));
	fHomeActionMenu->AddItem(new BMenuItem(
		B_TRANSLATE("Keep existing data"), new BMessage(kMsgHomeChanged)));
	fHomeActionMenu->ItemAt(0)->SetMarked(true);
	fHomeActionMenu->SetTargetForItems(this);
	fHomeActionField = new BMenuField("homeActionField",
		B_TRANSLATE("Home action:"), fHomeActionMenu);

	fHomeFilesystemMenu = new BPopUpMenu("homeFilesystems");
	fHomeFilesystemMenu->AddItem(new BMenuItem("ext4", NULL));
	fHomeFilesystemMenu->AddItem(new BMenuItem("xfs", NULL));
	fHomeFilesystemMenu->AddItem(new BMenuItem("btrfs", NULL));
	fHomeFilesystemMenu->ItemAt(0)->SetMarked(true);
	fHomeFilesystemField = new BMenuField("homeFsField",
		B_TRANSLATE("Home filesystem:"), fHomeFilesystemMenu);

	fTableMenu = new BPopUpMenu("tables");
	fTableMenu->AddItem(new BMenuItem("GPT", NULL));
	fTableMenu->AddItem(new BMenuItem("MBR", NULL));
	fTableMenu->ItemAt(0)->SetMarked(true);
	fTableField = new BMenuField("tableField",
		B_TRANSLATE("Partition table:"), fTableMenu);
	fTableMenu->SetTargetForItems(this);

	fExistingMenu = new BPopUpMenu("existing");
	fExistingMenu->SetTargetForItems(this);
	fExistingField = new BMenuField("existingField",
		B_TRANSLATE("Partition:"), fExistingMenu);

	fEspSizeField = new BTextControl("espSize",
		B_TRANSLATE("ESP size (MiB):"), "512", NULL);
	fEspSizeField->SetToolTip(B_TRANSLATE("0 removes the ESP; needed "
		"only for UEFI boots"));

	fBiosBootCheck = new BCheckBox("biosBoot",
		B_TRANSLATE("Create BIOS boot partition (1 MiB)"), NULL);
	fBiosBootCheck->SetValue(B_CONTROL_ON);

	fSwapMenu = new BPopUpMenu("swap");
	fSwapMenu->AddItem(new BMenuItem(B_TRANSLATE("New swap partition"),
		new BMessage(kMsgModeChanged)));
	fSwapMenu->AddItem(new BMenuItem(B_TRANSLATE("Swap file"),
		new BMessage(kMsgModeChanged)));
	fSwapMenu->AddItem(new BMenuItem(B_TRANSLATE("None"),
		new BMessage(kMsgModeChanged)));
	fSwapMenu->ItemAt(0)->SetMarked(true);
	fSwapMenu->SetTargetForItems(this);
	fSwapField = new BMenuField("swapField", B_TRANSLATE("Swap:"),
		fSwapMenu);

	BString ramSize;
	ramSize << installer_ram_mib();
	fSwapSizeField = new BTextControl("swapSize",
		B_TRANSLATE("Swap size (MiB):"), ramSize.String(), NULL);
	fSwapSizeField->SetToolTip(B_TRANSLATE("Defaults to the amount of "
		"RAM, which hibernation needs"));

	fPreview = new BTextView("preview");
	fPreview->MakeEditable(false);
	fPreview->SetExplicitMinSize(BSize(B_SIZE_UNSET, 120));

	fApplyButton = new BButton("apply", B_TRANSLATE("Use this plan"),
		new BMessage(kMsgApply));
	fCloseButton = new BButton("close", B_TRANSLATE("Cancel"),
		new BMessage(B_QUIT_REQUESTED));

	BLayoutBuilder::Group<>(this, B_VERTICAL, B_USE_SMALL_SPACING)
		.SetInsets(B_USE_WINDOW_INSETS)
		.Add(fDiskField)
		.Add(fModeField)
		.Add(fExistingField)
		.Add(fTableField)
		.Add(fEspSizeField)
		.Add(fBiosBootCheck)
		.Add(fSwapField)
		.Add(fSwapSizeField)
		.Add(fFilesystemField)
		.Add(fHomeField)
		.Add(fHomeActionField)
		.Add(fHomeFilesystemField)
		.Add(fPreview)
		.AddGroup(B_HORIZONTAL, B_USE_SMALL_SPACING)
			.AddGlue()
			.Add(fCloseButton)
			.Add(fApplyButton)
		.End();

	_ScanDisks();
	_ScanExistingPartitions();
	_ProbeUpgradeTargets();
	_RefreshHomeMenu();
	_UpdateControls();

	// UI state, so a run log can show what the menu ends up offering.
	BString modes;
	for (int32 i = 0; i < fModeMenu->CountItems(); i++) {
		BMenuItem* item = fModeMenu->ItemAt(i);
		if (item == NULL)
			continue;
		modes << (i > 0 ? ", " : "") << item->Label();
		if (item->IsMarked())
			modes << " [selected]";
	}
	fprintf(stderr, "[installer] target-setup action menu: %s\n",
		modes.String());

	CenterOnScreen();
}


void
TargetSetupWindow::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case kMsgModeChanged:
		case kMsgTableChanged:
		case kMsgDiskChosen:
			_RefreshHomeMenu();
			_UpdateControls();
			break;

		case kMsgHomeChanged:
			_UpdateControls();
			break;

		case TARGET_PARTITION:
			// Another root partition means another set of home candidates.
			_RefreshHomeMenu();
			_UpdateControls();
			break;

		case kMsgApply:
			_Apply();
			break;

		default:
			BWindow::MessageReceived(message);
	}
}


void
TargetSetupWindow::_ScanDisks()
{
	BMenuItem* item;
	while ((item = fDiskMenu->RemoveItem((int32)0)) != NULL)
		delete item;

	BDiskDeviceRoster roster;
	roster.RewindDevices();
	BDiskDevice device;
	while (roster.GetNextDevice(&device) == B_OK) {
		BPath path;
		if (device.IsReadOnlyMedia() || device.GetPath(&path) != B_OK)
			continue;
		BMessage* message = new BMessage(kMsgDiskChosen);
		message->AddString("disk", path.Path());
		message->AddInt64("size_mib", device.Size() / (1024 * 1024));
		BString label;
		BString contentName = device.ContentName();
		if (!contentName.IsEmpty())
			label.SetToFormat("%s (%s)", contentName.String(),
				path.Path());
		else
			label.SetTo(path.Path());
		fDiskMenu->AddItem(new BMenuItem(label.String(), message));
	}
	if (fDiskMenu->CountItems() > 0)
		fDiskMenu->ItemAt(0)->SetMarked(true);
}


void
TargetSetupWindow::_ScanExistingPartitions()
{
	BMenuItem* item;
	while ((item = fExistingMenu->RemoveItem((int32)0)) != NULL)
		delete item;

	fExistingDiskPath.Truncate(0);
	BDiskDeviceRoster roster;
	roster.RewindDevices();
	BDiskDevice device;
	while (roster.GetNextDevice(&device) == B_OK) {
		ExistingPartitionVisitor visitor(fExistingMenu,
			&fExistingDiskPath);
		device.VisitEachDescendant(&visitor);
	}
	if (fExistingMenu->CountItems() > 0)
		fExistingMenu->ItemAt(0)->SetMarked(true);
}


// One privileged, read-only pass over the candidate partitions. The helper
// mounts each device ro, looks for the install markers and prints one line
// per device; both output and wall time are capped so a stuck polkit agent
// cannot freeze this window's constructor.
static int32
run_probe(const char* args, BString& output)
{
	if (args == NULL || args[0] == '\0')
		return -1;

	int32 outPipe[2];
	if (pipe2(outPipe, O_CLOEXEC) < 0)
		return -1;

	pid_t pid = fork();
	if (pid < 0) {
		close(outPipe[0]);
		close(outPipe[1]);
		return -1;
	}
	if (pid == 0) {
		dup2(outPipe[1], STDOUT_FILENO);
		dup2(outPipe[1], STDERR_FILENO);
		close(outPipe[0]);
		close(outPipe[1]);

		// pkexec <helper> probe-install <devnode>...
		const int kMaxArgs = 24;
		char* argv[kMaxArgs];
		int argc = 0;
		argv[argc++] = const_cast<char*>("pkexec");
		argv[argc++] = const_cast<char*>(kInstallHelper);
		argv[argc++] = const_cast<char*>("probe-install");
		char* copy = strdup(args);
		if (copy != NULL) {
			for (char* token = strtok(copy, " "); token != NULL
					&& argc < kMaxArgs - 1; token = strtok(NULL, " ")) {
				argv[argc++] = token;
			}
		}
		argv[argc] = NULL;
		execv("/usr/bin/pkexec", argv);
		_exit(127);
	}
	close(outPipe[1]);

	fcntl(outPipe[0], F_SETFL, O_NONBLOCK);
	bigtime_t deadline = system_time() + 10 * 1000000LL;
	bool closed = false;
	while (!closed) {
		struct pollfd descriptor;
		descriptor.fd = outPipe[0];
		descriptor.events = POLLIN;
		descriptor.revents = 0;
		int32 waitMs = (int32)((deadline - system_time()) / 1000);
		if (waitMs <= 0)
			break;
		if (waitMs > 200)
			waitMs = 200;
		if (poll(&descriptor, 1, waitMs) < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if ((descriptor.revents & (POLLIN | POLLHUP)) == 0)
			continue;
		char buffer[1024];
		ssize_t n = read(outPipe[0], buffer, sizeof(buffer));
		if (n > 0) {
			output.Append(buffer, n);
			if (output.Length() > 8192)
				output.Remove(0, output.Length() - 8192);
		} else if (n == 0) {
			closed = true;
		} else if (errno != EAGAIN && errno != EINTR) {
			closed = true;
		}
	}
	close(outPipe[0]);

	// Never leave a helper (or a mount it took) behind.
	if (!closed)
		kill(pid, SIGKILL);
	int32 status = 0;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	if (!closed || !WIFEXITED(status))
		return -1;
	return WEXITSTATUS(status);
}


void
TargetSetupWindow::_ProbeUpgradeTargets()
{
	// The candidates the partition menu already holds; one probe run
	// covers all of them, so the window opens after a single pkexec.
	BString args;
	for (int32 i = 0; i < fExistingMenu->CountItems(); i++) {
		BMenuItem* item = fExistingMenu->ItemAt(i);
		if (item == NULL || item->Message() == NULL)
			continue;
		const char* devnode = NULL;
		if (item->Message()->FindString("devnode", &devnode) != B_OK)
			continue;
		args << " " << devnode;
	}
	if (args.Length() == 0)
		return;

	BString output;
	int32 status = run_probe(args.String(), output);
	if (status != 0) {
		fprintf(stderr, "[installer] target-setup: install probe failed "
			"(helper exit %d); no upgrade offered\n", status);
		return;
	}

	// One "<devnode> <yes|no> <marker> <name...>" line per candidate.
	int32 candidates = 0;
	int32 offset = 0;
	while (offset < output.Length()) {
		int32 end = output.FindFirst('\n', offset);
		if (end < 0)
			end = output.Length();
		BString line;
		output.CopyInto(line, offset, end - offset);
		offset = end + 1;
		line.Trim();
		if (line.IsEmpty())
			continue;

		char devnode[128];
		char result[16];
		char marker[256];
		if (sscanf(line.String(), "%127s %15s %255s", devnode, result,
				marker) != 3) {
			continue;
		}
		candidates++;
		if (strcmp(result, "yes") != 0) {
			fprintf(stderr, "[installer] target-setup: %s holds no "
				"install (%s)\n", devnode, marker);
			continue;
		}

		// Tag the menu entry: only a probed install may be upgraded.
		for (int32 i = 0; i < fExistingMenu->CountItems(); i++) {
			BMenuItem* item = fExistingMenu->ItemAt(i);
			if (item == NULL || item->Message() == NULL)
				continue;
			const char* itemNode = NULL;
			if (item->Message()->FindString("devnode", &itemNode) != B_OK
				|| strcmp(itemNode, devnode) != 0) {
				continue;
			}
			item->Message()->AddBool("upgrade", true);
		}
		fprintf(stderr, "[installer] target-setup: upgrade candidate %s "
			"(marker %s)\n", devnode, marker);
	}

	if (candidates == 0) {
		fprintf(stderr, "[installer] target-setup: install probe "
			"returned nothing; no upgrade offered\n");
		return;
	}

	// Offered next to erase, and only when there is something to upgrade.
	fUpgradeItem = new BMenuItem(B_TRANSLATE("Upgrade, keep data"),
		new BMessage(kMsgModeChanged));
	fModeMenu->AddItem(fUpgradeItem, 1);
}


void
TargetSetupWindow::_RefreshHomeMenu()
{
	// Keep a choice that survives the rebuild; anything else falls back
	// to None.
	BString chosen;
	BMenuItem* marked = fHomeMenu->FindMarked();
	if (marked != NULL && marked->Message() != NULL)
		marked->Message()->FindString("devnode", &chosen);

	BMenuItem* item;
	while ((item = fHomeMenu->RemoveItem((int32)0)) != NULL)
		delete item;
	fHomeMenu->AddItem(new BMenuItem(B_TRANSLATE("None"),
		new BMessage(kMsgHomeChanged)));

	BMenuItem* mode = fModeMenu->FindMarked();
	bool eraseMode = mode == NULL || fModeMenu->IndexOf(mode) == 0;
	BString excludedDevnode;
	BString excludedDisk;
	const char* excludeDevnode = NULL;
	const char* excludeDisk = NULL;
	if (eraseMode) {
		// The plan rebuilds this disk, so every partition on it goes.
		BMenuItem* diskItem = fDiskMenu->FindMarked();
		const char* disk = NULL;
		if (diskItem != NULL && diskItem->Message() != NULL
			&& diskItem->Message()->FindString("disk", &disk)
				== B_OK) {
			excludedDisk = disk;
			excludeDisk = excludedDisk.String();
		}
	} else {
		// The chosen existing partition is the root target itself.
		BMenuItem* existing = fExistingMenu->FindMarked();
		const char* devnode = NULL;
		if (existing != NULL && existing->Message() != NULL
			&& existing->Message()->FindString("devnode", &devnode)
				== B_OK) {
			excludedDevnode = devnode;
			excludeDevnode = excludedDevnode.String();
		}
	}

	BString diskPathOut;
	BDiskDeviceRoster roster;
	roster.RewindDevices();
	BDiskDevice device;
	while (roster.GetNextDevice(&device) == B_OK) {
		ExistingPartitionVisitor visitor(fHomeMenu, &diskPathOut,
			excludeDevnode, excludeDisk);
		device.VisitEachDescendant(&visitor);
	}

	int32 restore = 0;
	if (!chosen.IsEmpty()) {
		for (int32 i = 1; i < fHomeMenu->CountItems(); i++) {
			BMenuItem* candidate = fHomeMenu->ItemAt(i);
			const char* devnode = NULL;
			if (candidate->Message() != NULL
				&& candidate->Message()->FindString("devnode",
					&devnode) == B_OK
				&& chosen == devnode) {
				restore = i;
				break;
			}
		}
	}
	fHomeMenu->ItemAt(0)->SetMarked(restore == 0);
	if (restore > 0)
		fHomeMenu->ItemAt(restore)->SetMarked(true);
}


void
TargetSetupWindow::_UpdateControls()
{
	BMenuItem* marked = fModeMenu->FindMarked();
	bool eraseMode = marked == NULL || fModeMenu->IndexOf(marked) == 0;
	bool upgradeMode = marked != NULL && marked == fUpgradeItem;
	fDiskField->SetEnabled(eraseMode);
	fTableField->SetEnabled(eraseMode);
	fEspSizeField->SetEnabled(eraseMode);
	fExistingField->SetEnabled(!eraseMode);
	fSwapField->SetEnabled(eraseMode);
	BMenuItem* swap = fSwapMenu->FindMarked();
	fSwapSizeField->SetEnabled(eraseMode && swap != NULL
		&& fSwapMenu->IndexOf(swap) != 2);

	BMenuItem* table = fTableMenu->FindMarked();
	bool gpt = table == NULL || fModeMenu->IndexOf(table) == 0;
	fBiosBootCheck->SetEnabled(eraseMode && gpt);
	if (!gpt)
		fBiosBootCheck->SetValue(B_CONTROL_OFF);

	// Only a partition that probed as an install may be upgraded; the
	// others stay selectable for "format an existing partition".
	for (int32 i = 0; i < fExistingMenu->CountItems(); i++) {
		BMenuItem* item = fExistingMenu->ItemAt(i);
		if (item == NULL)
			continue;
		bool install = item->Message() != NULL
			&& item->Message()->FindBool("upgrade") == B_OK;
		item->SetEnabled(!upgradeMode || install);
	}
	BMenuItem* existing = fExistingMenu->FindMarked();
	if (upgradeMode && existing != NULL && !existing->IsEnabled()) {
		for (int32 i = 0; i < fExistingMenu->CountItems(); i++) {
			BMenuItem* item = fExistingMenu->ItemAt(i);
			if (item != NULL && item->IsEnabled()) {
				item->SetMarked(true);
				break;
			}
		}
	}
	BMenuItem* home = fHomeMenu->FindMarked();
	const char* homeDev = NULL;
	bool hasHome = home != NULL && home->Message() != NULL
		&& home->Message()->FindString("devnode", &homeDev) == B_OK;
	fHomeActionField->SetEnabled(hasHome);
	BMenuItem* homeAction = fHomeActionMenu->FindMarked();
	bool homeFormat = homeAction != NULL
		&& fHomeActionMenu->IndexOf(homeAction) == 0;
	fHomeFilesystemField->SetEnabled(hasHome && homeFormat);
}


bool
TargetSetupWindow::_BuildPlan(BString& planOut, BString& errorOut)
{
	BMenuItem* mode = fModeMenu->FindMarked();
	bool eraseMode = mode == NULL || fModeMenu->IndexOf(mode) == 0;
	bool upgradeMode = mode != NULL && mode == fUpgradeItem;

	BMenuItem* fsItem = fFilesystemMenu->FindMarked();
	BString filesystem = fsItem != NULL ? fsItem->Label() : "ext4";

	BPrivate::PartitionPlanBuilder builder;

	if (upgradeMode) {
		// The plan carries no operations at all: the partition table and
		// the filesystem stay exactly as they are, and the devnode the
		// upgrade runs against travels in the message instead.
		BMenuItem* existing = fExistingMenu->FindMarked();
		const char* devnode = NULL;
		if (existing == NULL || existing->Message() == NULL
			|| existing->Message()->FindString("devnode", &devnode)
				!= B_OK) {
			errorOut = B_TRANSLATE("No existing partition chosen.");
			return false;
		}
		if (existing->Message()->FindBool("upgrade") != B_OK) {
			errorOut = B_TRANSLATE("The chosen partition holds no V\\OS "
				"install to upgrade.");
			return false;
		}
		const char* disk = NULL;
		existing->Message()->FindString("disk", &disk);
		builder.SetDisk(disk != NULL ? disk : fExistingDiskPath.String());
	} else {
	// Root target, for the home-partition sanity checks below.
	const char* rootDevnode = NULL;
	const char* targetDisk = NULL;

	if (!eraseMode) {
		BMenuItem* existing = fExistingMenu->FindMarked();
		const char* devnode = NULL;
		if (existing == NULL || existing->Message() == NULL
			|| existing->Message()->FindString("devnode", &devnode)
				!= B_OK) {
			errorOut = B_TRANSLATE("No existing partition chosen.");
			return false;
		}
		rootDevnode = devnode;
		const char* disk = NULL;
		existing->Message()->FindString("disk", &disk);
		builder.SetDisk(disk != NULL ? disk : fExistingDiskPath.String());
		builder.AddFormat("f_root", devnode, filesystem.String(),
			"vitruvian-root", "root", NULL);
	} else {
		BMenuItem* diskItem = fDiskMenu->FindMarked();
		const char* disk = NULL;
		if (diskItem == NULL || diskItem->Message() == NULL
			|| diskItem->Message()->FindString("disk", &disk)
				!= B_OK) {
			errorOut = B_TRANSLATE("No disk chosen.");
			return false;
		}
		targetDisk = disk;
		BMenuItem* tableItem = fTableMenu->FindMarked();
		const char* tableType
			= (tableItem != NULL && fTableMenu->IndexOf(tableItem) == 1)
				? "mbr" : "gpt";

		off_t espSize = strtoll(fEspSizeField->Text(), NULL, 10);
		if (espSize < 0 || espSize > 4096) {
			errorOut = B_TRANSLATE("ESP size must be between 0 and "
				"4096 MiB.");
			return false;
		}
		bool biosBoot = fBiosBootCheck->Value() == B_CONTROL_ON
			&& strcmp(tableType, "gpt") == 0;

		BMenuItem* swapItem = fSwapMenu->FindMarked();
		int32 swapKind = swapItem != NULL ? fSwapMenu->IndexOf(swapItem) : 1;
		off_t swapSize = 0;
		if (swapKind != 2) {
			char* end = NULL;
			swapSize = strtoll(fSwapSizeField->Text(), &end, 10);
			if (end == fSwapSizeField->Text() || *end != '\0'
				|| swapSize <= 0) {
				errorOut = B_TRANSLATE("Swap size must be a number of "
					"MiB greater than 0.");
				return false;
			}
		}
		int64 diskMiB = 0;
		diskItem->Message()->FindInt64("size_mib", &diskMiB);

		builder.SetDisk(disk);
		builder.AddCreateTable("t0", tableType);
		off_t offset = 1;
		if (biosBoot) {
			builder.AddCreate("p_bios", offset, 1, "bios_boot",
				"none");
			offset += 1;
		}
		if (espSize > 0) {
			builder.AddCreate("p_esp", offset, espSize, "esp",
				"esp");
			builder.AddFormat("f_esp", "p_esp", "fat32", "ESP",
				"esp", NULL);
			BMessage flags;
			flags.AddString("flag", "esp");
			builder.AddSetFlags("sf_esp", "p_esp", flags);
			offset += espSize;
		}
		if (swapKind == 0) {
			// Swap goes last; 1 MiB stays free for the backup GPT.
			off_t rootSize = diskMiB - offset - swapSize - 1;
			if (rootSize < 4096) {
				errorOut = B_TRANSLATE("The swap partition leaves less "
					"than 4096 MiB for the root partition. Use a smaller "
					"swap or a swap file.");
				return false;
			}
			builder.AddCreate("p_root", offset, rootSize, "linux", "root");
			builder.AddFormat("f_root", "p_root", filesystem.String(),
				"vitruvian-root", "root", NULL);
			builder.AddCreate("p_swap", offset + rootSize, swapSize,
				"linux_swap", "swap");
			builder.AddFormat("f_swap", "p_swap", "swap", "swap", "swap",
				NULL);
		} else {
			builder.AddCreate("p_root", offset, -1, "linux", "root");
			builder.AddFormat("f_root", "p_root", filesystem.String(),
				"vitruvian-root", "root", NULL);
		}
	}

	BMenuItem* homeItem = fHomeMenu->FindMarked();
	const char* homeDev = NULL;
	if (homeItem != NULL && homeItem->Message() != NULL)
		homeItem->Message()->FindString("devnode", &homeDev);
	if (homeDev != NULL) {
		const char* homeDisk = NULL;
		homeItem->Message()->FindString("disk", &homeDisk);
		if (rootDevnode != NULL && strcmp(homeDev, rootDevnode) == 0) {
			errorOut = B_TRANSLATE("The home partition is the root "
				"partition.");
			return false;
		}
		if (targetDisk != NULL && homeDisk != NULL
			&& strcmp(homeDisk, targetDisk) == 0) {
			errorOut = B_TRANSLATE("The home partition is on the disk "
				"being erased.");
			return false;
		}
		BMenuItem* homeAction = fHomeActionMenu->FindMarked();
		if (homeAction != NULL
			&& fHomeActionMenu->IndexOf(homeAction) == 0) {
			BMenuItem* homeFsItem = fHomeFilesystemMenu->FindMarked();
			BString homeFs = homeFsItem != NULL
				? homeFsItem->Label() : "ext4";
			builder.AddFormat("f_home", homeDev, homeFs.String(),
				"vitruvian-home", "home", NULL);
		}
	}
	}

	if (!builder.IsValid()) {
		errorOut = B_TRANSLATE("The plan contains an invalid field.");
		return false;
	}
	planOut = builder.ToPlan();
	return true;
}


void
TargetSetupWindow::_Apply()
{
	BString plan;
	BString error;
	if (!_BuildPlan(plan, error)) {
		BAlert* alert = new BAlert(B_TRANSLATE("Cannot build plan"),
			error.String(), B_TRANSLATE("OK"), NULL, NULL,
			B_WIDTH_AS_USUAL, B_STOP_ALERT);
		alert->Go();
		return;
	}

	fPreview->SetText(plan.String());

	BMessage message(MSG_PLAN_READY);
	message.AddString("plan", plan);
	BMenuItem* mode = fModeMenu->FindMarked();
	BMenuItem* swapItem = fSwapMenu->FindMarked();
	if (mode != NULL && mode == fUpgradeItem) {
		// The devnode the upgrade runs against; the plan carries none.
		BMenuItem* existing = fExistingMenu->FindMarked();
		const char* devnode = NULL;
		if (existing != NULL && existing->Message() != NULL
			&& existing->Message()->FindString("devnode", &devnode)
				== B_OK) {
			message.AddString("upgrade", devnode);
		}
		// Swap stays the target's own; never ask the helper for a new one.
		message.AddString("swap", "none");
	} else if (fModeMenu->IndexOf(mode) == 0 && swapItem != NULL) {
		int32 swapKind = fSwapMenu->IndexOf(swapItem);
		message.AddString("swap", swapKind == 0 ? "partition"
			: swapKind == 1 ? "file" : "none");
		message.AddInt64("swap_size", strtoll(fSwapSizeField->Text(), NULL,
			10));
	}
	BMenuItem* homeItem = fHomeMenu->FindMarked();
	const char* homeDev = NULL;
	if (homeItem != NULL && homeItem->Message() != NULL
		&& homeItem->Message()->FindString("devnode", &homeDev) == B_OK) {
		message.AddString("home", homeDev);
	}
	fNotify.SendMessage(&message);
	PostMessage(B_QUIT_REQUESTED);
}
