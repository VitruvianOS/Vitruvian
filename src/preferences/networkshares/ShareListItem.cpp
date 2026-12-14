/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#include "ShareListItem.h"

#include <Catalog.h>


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "NetworkShares"


ShareListItem::ShareListItem(const ShareListEntry& entry)
	:
	BStringItem(""),
	fEntry(entry)
{
	UpdateItemText();
}


void
ShareListItem::UpdateItemText()
{
	const VosNetworkShareSpec& spec = fEntry.spec;
	BString text;
	text << spec.server.c_str();
	if (spec.protocol == kShareProtocolNFS)
		text << ":" << spec.exportName.c_str();
	else
		text << "/" << spec.exportName.c_str();
	text << "  ->  " << spec.mountPoint.c_str();
	text << "  [" << VosNetworkSharesProtocolName(spec.protocol) << ", "
		<< VosNetworkSharesModeName(spec.mode) << "]";

	if (fEntry.mounted)
		text << "  " << B_TRANSLATE("mounted");
	else if (fEntry.unreachable)
		text << "  " << B_TRANSLATE("unreachable");
	else
		text << "  " << B_TRANSLATE("not mounted");

	SetText(text.String());
}
