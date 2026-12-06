/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef SERVICES_DEFS_H
#define SERVICES_DEFS_H

#include <Font.h>
#include <Rect.h>
#include <Size.h>
#include <SupportDefs.h>


#define kServicesSignature "application/x-vnd.vos-Services"


// Worker (BLooper) requests.
enum {
	kMsgSetManager		= 'svsm',	// "system" | "user"
	kMsgReload			= 'svrl',
	kMsgStartUnit		= 'svst',
	kMsgStopUnit		= 'svsp',
	kMsgRestartUnit		= 'svrs',
	kMsgEnableUnit		= 'sven',
	kMsgDisableUnit		= 'svds',
	kMsgLoadJournal		= 'svjl',
	kMsgShutdown		= 'svsd'
};

// Worker replies / bus signals delivered to the window.
enum {
	kMsgUnitsReady		= 'svLR',
	kMsgUnitsBatch		= 'svBT',
	kMsgUnitUpdated		= 'svUP',
	kMsgUnitRemoved		= 'svRM',
	kMsgJournalReady	= 'svJR',
	kMsgActionDone		= 'svAD',
	kMsgError			= 'svER'
};

// UI-side messages.
enum {
	kMsgFilterChanged	= 'svfc',
	kMsgAllUnitsToggled	= 'svat',
	kMsgManagerChanged	= 'svmc',
	kMsgUnitSelected	= 'svus',
	kMsgStart			= 'svgo',
	kMsgStop			= 'svno',
	kMsgRestart			= 'svrn',
	kMsgEnable			= 'svne',
	kMsgDisable			= 'svde'
};


// Window geometry scales with the plain font (12 pt = 1.0).
static inline float
services_scale()
{
	return be_plain_font->Size() / 12.0f;
}


static inline BSize
services_min_size()
{
	return BSize(500 * services_scale(), 360 * services_scale());
}


static inline BRect
services_default_frame()
{
	return BRect(0, 0, 840 * services_scale(), 600 * services_scale());
}


enum unit_filter {
	kFilterServicesOnly	= 0,
	kFilterAllUnits		= 1
};


#endif // SERVICES_DEFS_H
