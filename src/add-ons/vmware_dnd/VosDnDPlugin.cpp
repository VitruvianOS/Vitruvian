// Copyright 2026, Angelo Scarnà. All rights reserved.
// Distributed under the terms of the MIT License.

// Drag and drop from a VMware host, as a plugin of "vmtoolsd -n vmusr". It
// takes the place of the X11 plugin of open-vm-tools: every file drag is
// accepted, and what the host transfers ends up on the Desktop.

#define G_LOG_DOMAIN "dndVos"

#include <glib.h>

extern "C" {
#include "vmware/tools/plugin.h"
#include "vmware/tools/utils.h"
#include "dndClipboard.h"
}

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>

#include "vmware.h"
#include "guestDnDCPMgr.hh"

#include "StagedFiles.h"


// Set VMWARE_DND_DEBUG to trace the drags on stderr.
#define TRACE(...) \
	do { \
		if (getenv("VMWARE_DND_DEBUG") != NULL) \
			fprintf(stderr, "vmware_dnd: " __VA_ARGS__); \
	} while (0)


class DesktopDropTarget : public sigc::trackable {
public:
	DesktopDropTarget(GuestDnDMgr* manager)
		:
		fManager(manager)
	{
		manager->srcDragBeginChanged.connect(
			sigc::mem_fun(*this, &DesktopDropTarget::_DragBegin));
		manager->srcDropChanged.connect(
			sigc::mem_fun(*this, &DesktopDropTarget::_Drop));
		manager->srcCancelChanged.connect(
			sigc::mem_fun(*this, &DesktopDropTarget::_Cancel));
		manager->getFilesDoneChanged.connect(
			sigc::mem_fun(*this, &DesktopDropTarget::_FilesDone));
	}

private:
	void _DragBegin(const CPClipboard* clipboard, std::string stagingDir)
	{
		bool files = CPClipboard_ItemExists(clipboard, CPFORMAT_FILELIST);
		TRACE("drag from the host, files: %d, staging in %s\n", files,
			stagingDir.c_str());

		fStagingDir = files ? stagingDir : "";
		fManager->SrcUIDragBeginDone();
		fManager->SrcUIUpdateFeedback(files ? DROP_COPY : DROP_NONE);
	}

	void _Drop()
	{
		TRACE("dropped, waiting for the files\n");
	}

	void _Cancel()
	{
		TRACE("drag cancelled\n");
	}

	void _FilesDone(bool success)
	{
		TRACE("transfer %s\n", success ? "done" : "failed");
		const char* home = getenv("HOME");
		if (!success || fStagingDir.empty() || home == NULL)
			return;

		// Read at each drop, so that a change applies at once.
		std::filesystem::path destination = VMwareDnD::DropFolder(home);
		int failed = VMwareDnD::MoveStagedFiles(fStagingDir, destination);
		if (failed != 0) {
			g_warning("%d files left in %s\n", failed, fStagingDir.c_str());
		} else
			TRACE("files moved to %s\n", destination.c_str());
		fStagingDir.clear();
	}

	GuestDnDMgr*	fManager;
	std::string		fStagingDir;
};


static GuestDnDMgr* sManager;
static DesktopDropTarget* sDropTarget;


static bool
send_rpc(ToolsAppCtx* context, const char* request, char** reply)
{
	size_t length = 0;
	return RpcChannel_Send(context->rpc, request, strlen(request), reply,
		reply != NULL ? &length : NULL);
}


static GArray*
capabilities(gpointer source, ToolsAppCtx* context, gboolean set,
	gpointer data)
{
	if (!set)
		return NULL;

	char* reply = NULL;
	if (!send_rpc(context, "tools.capability.dnd_version 4", NULL)
		|| !send_rpc(context, "vmx.capability.dnd_version", &reply)) {
		TRACE("the host refused the drag and drop capability\n");
		return NULL;
	}

	int version = reply != NULL ? atoi(reply) : 0;
	vm_free(reply);
	TRACE("host drag and drop version %d\n", version);

	if (version == 3)
		send_rpc(context, "tools.capability.dnd_version 3", NULL);
	if (version >= 3)
		sManager->VmxDnDVersionChanged(version > 4 ? 4 : version);
	return NULL;
}


static gboolean
set_option(gpointer source, ToolsAppCtx* context, const gchar* option,
	const gchar* value, gpointer data)
{
	if (option == NULL || value == NULL
		|| strcmp(option, "enableDnD") != 0) {
		return FALSE;
	}

	bool enabled = strcmp(value, "1") == 0;
	TRACE("drag and drop %s by the host\n", enabled ? "enabled" : "disabled");
	sManager->SetDnDAllowed(enabled);
	return TRUE;
}


static void
shutdown_plugin(gpointer source, ToolsAppCtx* context, gpointer data)
{
	delete sDropTarget;
	sDropTarget = NULL;
	sManager = NULL;
	GuestDnDCPMgr::Destroy();
}


extern "C" TOOLS_MODULE_EXPORT ToolsPluginData*
ToolsOnLoad(ToolsAppCtx* context)
{
	static ToolsPluginData registration = { "dndVos", NULL, NULL };

	if (context->rpc == NULL)
		return NULL;

	GuestDnDCPMgr* manager = GuestDnDCPMgr::GetInstance();
	manager->Init(context);
	manager->SetCaps(DND_CP_CAP_VALID | DND_CP_CAP_DND | DND_CP_CAP_FILE_DND);
	sManager = manager->GetDnDMgr();
	sDropTarget = new DesktopDropTarget(sManager);

	static ToolsPluginSignalCb signals[] = {
		{ TOOLS_CORE_SIG_CAPABILITIES, (void*)capabilities, NULL },
		{ TOOLS_CORE_SIG_SET_OPTION, (void*)set_option, NULL },
		{ TOOLS_CORE_SIG_SHUTDOWN, (void*)shutdown_plugin, NULL }
	};
	ToolsAppReg registrations[] = {
		{ TOOLS_APP_SIGNALS, VMTools_WrapArray(signals, sizeof(*signals),
			G_N_ELEMENTS(signals)) }
	};
	registration.regs = VMTools_WrapArray(registrations,
		sizeof(*registrations), G_N_ELEMENTS(registrations));
	TRACE("loaded\n");
	return &registration;
}
