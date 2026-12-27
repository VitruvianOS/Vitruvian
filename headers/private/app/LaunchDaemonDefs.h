/*
 * Copyright 2015-2018, Haiku, Inc. All Rights Reserved.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		Axel Dörfler, axeld@pinc-software.de
 */
#ifndef LAUNCH_DAEMON_DEFS_H
#define LAUNCH_DAEMON_DEFS_H


//!	launch_daemon interface


#include <Errors.h>
#include <Roster.h>


namespace BPrivate {


#define kLaunchDaemonSignature "application/x-vnd.vos-launch_daemon"
#ifdef TEST_MODE
#	define B_LAUNCH_DAEMON_PORT_NAME "test:launch_daemon"
#else
#	define B_LAUNCH_DAEMON_PORT_NAME "system:launch_daemon"
#endif


// Message constants
enum {
	B_GET_LAUNCH_DATA			= 'lnda',
	B_LAUNCH_TARGET				= 'lntg',
	B_STOP_LAUNCH_TARGET		= 'lnst',
	B_LAUNCH_JOB				= 'lnjo',
	B_ENABLE_LAUNCH_JOB			= 'lnje',
	B_STOP_LAUNCH_JOB			= 'lnsj',
	B_LAUNCH_SESSION			= 'lnse',
	B_REGISTER_SESSION_DAEMON	= 'lnrs',
	B_REGISTER_LAUNCH_EVENT		= 'lnre',
	B_UNREGISTER_LAUNCH_EVENT	= 'lnue',
	B_NOTIFY_LAUNCH_EVENT		= 'lnne',
	B_RESET_STICKY_LAUNCH_EVENT	= 'lnRe',
	B_GET_LAUNCH_TARGETS		= 'lngt',
	B_GET_LAUNCH_JOBS			= 'lngj',
	B_GET_LAUNCH_TARGET_INFO	= 'lntI',
	B_GET_LAUNCH_JOB_INFO		= 'lnjI',
	B_GET_LAUNCH_LOG			= 'lnLL',

	// Janus login broker; sender_uid-gated to vos_login uid.
	B_JANUS_AUTH_REQUEST		= 'jnaR',
	B_JANUS_LOGIN_OK			= 'jnlO',
	// Janus logout: sender_uid-gated to the currently authenticated
	// user's uid; ignored if a system shutdown is already in flight.
	B_JANUS_LOGOUT				= 'jnlX',

	// Screen lock: LOCK_SESSION from the session user or root, UNLOCK_AUTH
	// from the session user (PAM), LOCKER_DIED from app_server (relaunch).
	B_JANUS_LOCK_SESSION		= 'jnLS',
	B_JANUS_UNLOCK_AUTH			= 'jnUA',
	B_JANUS_LOCKER_DIED			= 'jnLD',
	// Written to the port named "policy_server:session-lock" after the
	// screen locks; listeners drop session-scoped remembered grants.
	B_JANUS_SESSION_LOCKED		= 'jnLK',

	// Greeter -> janus (greeter uid or root only): LIST_SESSIONS replies
	// with a "user" string per running user session; SWITCH_TO_SESSION
	// ("user" string) locks that session if needed and shows its VT.
	B_JANUS_LIST_SESSIONS		= 'jnLQ',
	B_JANUS_SWITCH_TO_SESSION	= 'jnSS',
	// Session user -> janus: lock the sender's session, show the greeter.
	B_JANUS_SWITCH_USER			= 'jnSU',

	// input_server asks janus to switch VT ("vt" int32); relayed to the
	// current janus_session's control port, since that owns the seat.
	B_JANUS_SWITCH_VT			= 'jnvt',
	// registrar -> janus_session ("ending" bool): a logout or shutdown
	// started or was cancelled; clean exits are not restarted meanwhile.
	B_JANUS_SESSION_ENDING		= 'jnsE',

	// janus_session -> supervisor at startup ("port" string, "uid" int32,
	// "greeter" bool): registers this login's local control port.
	B_JANUS_SESSION_HELLO		= 'jnsH',
	// janus_session -> supervisor per spawned child ("name", "signature"
	// strings, "pid", "port" int32): mirrors it into the app registry.
	B_JANUS_REGISTER_APP		= 'jnrA',
	// janus_session -> supervisor when a child is reaped ("signature"
	// string, "pid" int32): drops that row from the app registry.
	B_JANUS_UNREGISTER_APP		= 'jnuA',
	// janus_session -> supervisor after a supervised app_server relaunch
	// became ready: replay the screen lock if one is active.
	B_JANUS_APP_SERVER_RESTARTED	= 'jnar',

	// supervisor -> janus_session control port, uid 0 only: the lookups that
	// reach into the session namespace. APP_SERVER relays a screen lock or
	// unlock to app_server ("what" int32, "team" int32 optional); LOCK_NOTIFY
	// writes B_JANUS_SESSION_LOCKED to the polkit agent's port;
	// UNLOCKER_START forks the locker as the user and replies its "pid"
	// int32; UNLOCKER_STOP ends it. Replies carry the status in what.
	B_JANUS_SESSION_APP_SERVER	= 'jnsA',
	B_JANUS_SESSION_LOCK_NOTIFY	= 'jnsN',
	B_JANUS_SESSION_UNLOCKER_START	= 'jnsU',
	B_JANUS_SESSION_UNLOCKER_STOP	= 'jnsS',
};


}	// namespace BPrivate


#endif	// LAUNCH_DAEMON_DEFS_H

