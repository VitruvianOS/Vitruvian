/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the GPL License.
 */

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <pwd.h>
#include <shadow.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <dirent.h>
#include <sys/sysmacros.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <unistd.h>

#include <linux/input.h>
#include <linux/vt.h>

extern "C" {
#include <security/pam_appl.h>
#include <systemd/sd-bus.h>
#include <systemd/sd-daemon.h>
}

#include <AppDefs.h>
#include <DataIO.h>
#include <Message.h>
#include <Messenger.h>
#include <MessengerPrivate.h>
#include <OS.h>
#include <BFutexLocker.h>
#include <TokenSpace.h>

#include <kernel/util/KMessage.h>

#include <LaunchDaemonDefs.h>
#include <NexusNamespace.h>
#include <RegistrarDefs.h>
#include <SupervisionRules.h>
#include <syscalls.h>

#include "../janus_session/RestrictedSession.h"


static bool is_graphical_login_allowed(struct passwd* pw);


static const char*
runtime_dir()
{
	static char dir[PATH_MAX] = "";
	if (dir[0] != '\0')
		return dir;

	const char* xdg = getenv("XDG_RUNTIME_DIR");
	if (xdg != NULL && *xdg != '\0')
		snprintf(dir, sizeof(dir), "%s/vos", xdg);
	else
		snprintf(dir, sizeof(dir), "/run/vos");
	mkdir(dir, 0755);
	return dir;
}


struct JanusApp {
	char    name[64];
	char    signature[256];
	pid_t   pid;
	port_id port;
};

#define JANUS_MAX_APPS 32
#define JANUS_MAX_USER_SESSIONS 4
// The greeter plus the user sessions.
#define JANUS_MAX_SESSIONS (JANUS_MAX_USER_SESSIONS + 1)
#define JANUS_GREETER_VT 1
#define JANUS_LAST_VT 5

struct Session {
	bool    used;		// slot reserved, pid may still be -1
	bool    removing;	// being torn down; the reaper leaves it alone
	pid_t   pid;
	char    user[64];
	char    home[PATH_MAX];
	uid_t   uid;
	gid_t   gid;
	bool    greeter;
	int     vt;
	char    controlPort[64];	// set once janus_session's HELLO arrives
	JanusApp apps[JANUS_MAX_APPS];
	int     appCount;
	bool    locked;
	pid_t   unlockAppPid;
	int32   unlockFailures;
	bigtime_t unlockLockedUntil;
};

static Session              sSessions[JANUS_MAX_SESSIONS];
static int                  sCurrentSession = 0;	// the one on screen
static BFutexLocker         sSessionLock;
static BFutexLocker         sAppsLock;


static void
session_init(Session& s)
{
	memset(&s, 0, sizeof(s));
	s.pid = -1;
	s.uid = (uid_t)-1;
	s.gid = (gid_t)-1;
	s.unlockAppPid = -1;
}


static __attribute__((constructor)) void
sessions_init()
{
	for (int i = 0; i < JANUS_MAX_SESSIONS; i++)
		session_init(sSessions[i]);
}


// The helpers below need sSessionLock held by the caller.
static int
session_by_pid(pid_t pid)
{
	if (pid <= 0)
		return -1;
	for (int i = 0; i < JANUS_MAX_SESSIONS; i++)
		if (sSessions[i].used && sSessions[i].pid == pid)
			return i;
	return -1;
}


static int
session_by_uid(uid_t uid)
{
	if (uid == (uid_t)-1)
		return -1;
	for (int i = 0; i < JANUS_MAX_SESSIONS; i++)
		if (sSessions[i].used && sSessions[i].uid == uid)
			return i;
	return -1;
}


static int
session_by_vt(int vt)
{
	for (int i = 0; i < JANUS_MAX_SESSIONS; i++)
		if (sSessions[i].used && sSessions[i].vt == vt)
			return i;
	return -1;
}


static int
greeter_session()
{
	for (int i = 0; i < JANUS_MAX_SESSIONS; i++)
		if (sSessions[i].used && !sSessions[i].removing
				&& sSessions[i].greeter)
			return i;
	return -1;
}


static int
user_session_count()
{
	int count = 0;
	for (int i = 0; i < JANUS_MAX_SESSIONS; i++)
		if (sSessions[i].used && !sSessions[i].greeter)
			count++;
	return count;
}


static int
free_session_slot()
{
	for (int i = 0; i < JANUS_MAX_SESSIONS; i++)
		if (!sSessions[i].used)
			return i;
	return -1;
}


// A user session takes the lowest free VT above the greeter's; the first
// session of a boot with no greeter keeps the console VT.
static int
free_session_vt(bool greeter)
{
	bool any = false;
	for (int i = 0; i < JANUS_MAX_SESSIONS; i++)
		any = any || sSessions[i].used;
	int first = (greeter || !any) ? JANUS_GREETER_VT : JANUS_GREETER_VT + 1;
	for (int vt = first; vt <= JANUS_LAST_VT; vt++)
		if (session_by_vt(vt) < 0)
			return vt;
	return -1;
}


static int
session_by_ancestry(pid_t pid)
{
	for (int depth = 0; depth < 8 && pid > 1; depth++) {
		int slot = session_by_pid(pid);
		if (slot >= 0)
			return slot;
		char path[64];
		snprintf(path, sizeof(path), "/proc/%d/stat", (int)pid);
		FILE* f = fopen(path, "re");
		if (f == NULL)
			return -1;
		int parent = 0;
		char line[512];
		if (fgets(line, sizeof(line), f) != NULL) {
			const char* rparen = strrchr(line, ')');
			char state;
			if (rparen == NULL
					|| sscanf(rparen + 1, " %c %d", &state, &parent) != 2)
				parent = 0;
		}
		fclose(f);
		pid = parent;
	}
	return -1;
}


// The session a message belongs to: the janus_session pid, the user's uid,
// then (for root senders) the janus_session an ancestor process belongs to,
// and finally the one on screen.
static int
session_for_sender(uid_t uid, pid_t pid)
{
	int slot = session_by_pid(pid);
	if (slot < 0 && uid != 0)
		slot = session_by_uid(uid);
	if (slot < 0 && uid == 0)
		slot = session_by_ancestry(pid);
	if (slot < 0 && uid == 0 && sSessions[sCurrentSession].used)
		slot = sCurrentSession;
	return slot;
}


static bool  sSystemMode = false;
static bool  sGreeterMode = false;


static bool
resolve_initial_identity(char* outUser, size_t outUserSize, bool* outGreeter)
{
	if (getuid() != 0) {
		struct passwd* pw = getpwuid(getuid());
		if (pw == NULL)
			return false;
		strlcpy(outUser, pw->pw_name, outUserSize);
		*outGreeter = false;
		sSystemMode = false;
		return true;
	}

	sSystemMode = true;

	char autoName[64] = "";
	FILE* alf = fopen("/etc/vos/autologin", "r");
	if (alf != NULL) {
		if (fgets(autoName, sizeof(autoName), alf) != NULL) {
			size_t len = strlen(autoName);
			while (len > 0 && (autoName[len - 1] == '\n'
					|| autoName[len - 1] == '\r'
					|| autoName[len - 1] == ' '
					|| autoName[len - 1] == '\t'))
				autoName[--len] = '\0';
		}
		fclose(alf);
	}

	const char* blocker = autoName[0] != '\0'
		? restricted_session_blocker(autoName) : NULL;
	if (blocker != NULL) {
		fprintf(stderr, "janus: autologin of %s skipped: %s\n", autoName,
			blocker);
		autoName[0] = '\0';
	}

	if (autoName[0] != '\0' && is_graphical_login_allowed(getpwnam(autoName))) {
		strlcpy(outUser, autoName, outUserSize);
		*outGreeter = false;
	} else if (sGreeterMode) {
		strlcpy(outUser, "vos_login", outUserSize);
		*outGreeter = true;
	} else {
		const char* name = getenv("VOS_DEFAULT_USER");
		if (name == NULL || *name == '\0')
			name = "vos-live";
		strlcpy(outUser, name, outUserSize);
		*outGreeter = false;
	}
	return true;
}


static volatile bool   sRunning       = true;
static volatile bool   sShuttingDown  = false;

static port_id sLaunchPort = -1;

static void janus_handle_shutdown(bool reboot);
static void jdbg(const char* fmt, ...);


// sAppsLock must be held.
static int
find_app_by_sig(int slot, const char* sig)
{
	Session& s = sSessions[slot];
	for (int i = 0; i < s.appCount; i++)
		if (strcmp(s.apps[i].signature, sig) == 0)
			return i;
	return -1;
}


static void
invalidate_app_by_pid(pid_t pid)
{
	sAppsLock.Lock();
	for (int slot = 0; slot < JANUS_MAX_SESSIONS; slot++) {
		Session& s = sSessions[slot];
		for (int i = 0; i < s.appCount; i++) {
			if (s.apps[i].pid == pid) {
				s.apps[i].pid  = -1;
				s.apps[i].port = -1;
			}
		}
	}
	sAppsLock.Unlock();
}


static void
handle_get_launch_data(BMessage* msg, uid_t senderUid, pid_t senderTeam)
{
	const char* signature = NULL;
	if (msg->FindString("name", &signature) != B_OK || signature == NULL) {
		BMessage reply(B_ERROR);
		msg->SendReply(&reply);
		return;
	}

	sSessionLock.Lock();
	int slot = session_for_sender(senderUid, senderTeam);
	sSessionLock.Unlock();
	if (slot < 0) {
		BMessage reply(B_NAME_NOT_FOUND);
		msg->SendReply(&reply);
		return;
	}

	// janus_session mirrors its fan-out here fire-and-forget, and those are
	// not our children to reap, so a row can outlive the server it names.
	sAppsLock.Lock();
	JanusApp* apps = sSessions[slot].apps;
	int idx = find_app_by_sig(slot, signature);
	port_id port = -1;
	pid_t   pid  = -1;
	if (idx >= 0 && apps[idx].port >= 0) {
		port_info info;
		if (get_port_info(apps[idx].port, &info) == B_OK) {
			port = apps[idx].port;
			pid  = apps[idx].pid;
		} else {
			apps[idx].pid  = -1;
			apps[idx].port = -1;
		}
	}
	sAppsLock.Unlock();

	if (port >= 0) {
		BMessage reply(B_OK);
		reply.AddInt32("port", (int32)port);
		reply.AddInt32("team", (int32)pid);
		msg->SendReply(&reply);
		return;
	}

	BMessage reply(B_NAME_NOT_FOUND);
	msg->SendReply(&reply);
}


// Messages that steer a session or the machine come from the processes of
// a session (or root). With no session at all, anyone may.
static bool
sender_may_control_session(uid_t sender_uid)
{
	sSessionLock.Lock();
	bool any = false;
	bool match = false;
	for (int i = 0; i < JANUS_MAX_SESSIONS; i++) {
		if (!sSessions[i].used)
			continue;
		any = true;
		if (sSessions[i].uid == sender_uid)
			match = true;
	}
	sSessionLock.Unlock();

	return sender_uid == 0 || !any || match;
}


static void
handle_register_app(BPrivate::KMessage& kmsg, uid_t sender_uid,
	pid_t sender_team)
{
	if (!sender_may_control_session(sender_uid)) {
		fprintf(stderr, "janus: B_JANUS_REGISTER_APP rejected from uid=%u\n",
			(unsigned)sender_uid);
		return;
	}

	const char* name = NULL;
	const char* signature = NULL;
	int32 pid = -1;
	int32 port = -1;
	if (kmsg.FindString("name", &name) != B_OK
			|| kmsg.FindString("signature", &signature) != B_OK
			|| kmsg.FindInt32("pid", &pid) != B_OK
			|| kmsg.FindInt32("port", &port) != B_OK
			|| name == NULL || signature == NULL
			|| name[0] == '\0' || strchr(name, '/') != NULL)
		return;

	sSessionLock.Lock();
	int slot = session_for_sender(sender_uid, sender_team);
	sSessionLock.Unlock();
	if (slot < 0)
		return;

	sAppsLock.Lock();
	Session& s = sSessions[slot];
	// Match live rows too: find_app_by_sig() returns the first hit, so a
	// row left behind by a dead server would shadow its replacement.
	int idx = find_app_by_sig(slot, signature);
	if (idx < 0 && s.appCount < JANUS_MAX_APPS)
		idx = s.appCount++;
	if (idx >= 0) {
		JanusApp& app = s.apps[idx];
		strlcpy(app.name, name, sizeof(app.name));
		strlcpy(app.signature, signature, sizeof(app.signature));
		app.pid  = (pid_t)pid;
		app.port = (port_id)port;
	}
	sAppsLock.Unlock();
}


static void
handle_unregister_app(BPrivate::KMessage& kmsg, uid_t sender_uid,
	pid_t sender_team)
{
	if (!sender_may_control_session(sender_uid)) {
		fprintf(stderr, "janus: B_JANUS_UNREGISTER_APP rejected from uid=%u\n",
			(unsigned)sender_uid);
		return;
	}

	const char* signature = NULL;
	int32 pid = -1;
	if (kmsg.FindString("signature", &signature) != B_OK
			|| kmsg.FindInt32("pid", &pid) != B_OK || signature == NULL)
		return;

	sSessionLock.Lock();
	int slot = session_for_sender(sender_uid, sender_team);
	sSessionLock.Unlock();
	if (slot < 0)
		return;

	sAppsLock.Lock();
	JanusApp* apps = sSessions[slot].apps;
	int idx = find_app_by_sig(slot, signature);
	// Only if the pid still matches: a replacement may already have
	// registered, and this late notice must not clear the live row.
	if (idx >= 0 && apps[idx].pid == (pid_t)pid) {
		apps[idx].pid  = -1;
		apps[idx].port = -1;
	}
	sAppsLock.Unlock();
}


static void
handle_session_hello(BPrivate::KMessage& kmsg, pid_t sender_pid)
{
	const char* port = NULL;
	int32 uid = -1;
	bool greeter = false;
	if (kmsg.FindString("port", &port) != B_OK || port == NULL
			|| kmsg.FindInt32("uid", &uid) != B_OK) {
		fprintf(stderr, "janus_session HELLO missing fields\n");
		return;
	}
	kmsg.FindBool("greeter", &greeter);

	sSessionLock.Lock();
	int slot = session_by_pid(sender_pid);
	if (slot < 0) {
		fprintf(stderr, "janus: HELLO from pid=%d, not a session; "
			"ignoring\n", (int)sender_pid);
	} else {
		Session& s = sSessions[slot];
		strlcpy(s.controlPort, port, sizeof(s.controlPort));
		s.uid = (uid_t)uid;
		s.greeter = greeter;
	}
	sSessionLock.Unlock();
}


// Every server belongs to the login: hand the job to that session's
// janus_session so systemctl and the fan-out share one instance. Root-only.
static void
handle_launch_job(BPrivate::KMessage& kmsg, uid_t sender_uid,
	pid_t sender_team)
{
	if (sender_uid != 0) {
		fprintf(stderr, "janus: B_LAUNCH_JOB rejected from uid=%u\n",
			(unsigned)sender_uid);
		BPrivate::KMessage reply(B_NOT_ALLOWED);
		kmsg.SendReply(&reply);
		return;
	}

	const char* name = NULL;
	if (kmsg.FindString("name", &name) != B_OK || name == NULL) {
		BPrivate::KMessage reply(B_BAD_VALUE);
		kmsg.SendReply(&reply);
		return;
	}

	sSessionLock.Lock();
	int slot = session_for_sender(sender_uid, sender_team);
	char control[64] = "";
	if (slot >= 0)
		strlcpy(control, sSessions[slot].controlPort, sizeof(control));
	sSessionLock.Unlock();

	port_id sessionPort = control[0] != '\0' ? find_port(control) : -1;
	if (sessionPort >= 0) {
		BPrivate::KMessage fwd(BPrivate::B_LAUNCH_JOB);
		fwd.AddString("name", name);
		if (fwd.SendTo(sessionPort, -1, kmsg.ReplyPort(),
				kmsg.ReplyToken()) >= B_OK)
			return;
	}
	// No session yet: tell the caller to come back rather than fail.
	BPrivate::KMessage reply(B_BUSY);
	kmsg.SendReply(&reply);
}


static int
pam_auth_conv(int num, const struct pam_message** msg,
	struct pam_response** resp, void* data)
{
	const char* password = (const char*)data;
	if (num <= 0 || msg == NULL || resp == NULL)
		return PAM_CONV_ERR;

	struct pam_response* r = (struct pam_response*)calloc(num,
		sizeof(struct pam_response));
	if (r == NULL)
		return PAM_BUF_ERR;

	for (int i = 0; i < num; i++) {
		const char* answer = NULL;
		if (msg[i]->msg_style == PAM_PROMPT_ECHO_OFF)
			answer = (password != NULL) ? password : "";
		else if (msg[i]->msg_style == PAM_PROMPT_ECHO_ON)
			answer = "";
		if (answer == NULL)
			continue;
		r[i].resp = strdup(answer);
		if (r[i].resp == NULL) {
			for (int j = 0; j < i; j++)
				free(r[j].resp);
			free(r);
			return PAM_BUF_ERR;
		}
	}
	*resp = r;
	return PAM_SUCCESS;
}


static char      sAuthenticatedUser[64] = "";
static bigtime_t sAuthenticatedAt = 0;
static const bigtime_t kAuthWindowUsec = 30 * 1000000LL;


static bool
is_live_persona_allowed()
{
	struct stat st;
	if (stat("/etc/vos/live", &st) != 0)
		return false;
	if (stat("/var/lib/vos/first-boot-done", &st) == 0)
		return false;
	return true;
}


static bool
is_graphical_login_allowed(struct passwd* pw)
{
	if (pw == NULL)
		return false;
	if (pw->pw_uid == 0)
		return false;
	if (strcmp(pw->pw_name, "vos_login") == 0)
		return false;
	if (pw->pw_shell != NULL
			&& (strstr(pw->pw_shell, "nologin") != NULL
				|| strstr(pw->pw_shell, "/false") != NULL))
		return false;
	if (strcmp(pw->pw_name, "vos-live") == 0)
		return is_live_persona_allowed();
	if (pw->pw_uid < 1000)
		return false;
	return true;
}


// Credential verification only (pam_authenticate/pam_acct_mgmt); never
// opens a session.
static bool
verify_password(const char* username, const char* password, const char* tty)
{
	if (username == NULL || *username == '\0' || password == NULL)
		return false;
	if (!is_graphical_login_allowed(getpwnam(username))) {
		fprintf(stderr, "janus: graphical login refused for %s\n", username);
		return false;
	}

	struct pam_conv conv = { pam_auth_conv, (void*)password };
	pam_handle_t* h = NULL;
	int r = pam_start("vitruvian-auth", username, &conv, &h);
	if (r != PAM_SUCCESS)
		return false;

	// No PAM_RHOST: pam_faillock records the source as TTY only when it is
	// unset, and PAM_TTY must be a device name (not ":0").
	pam_set_item(h, PAM_RUSER, "vos_login");
	pam_set_item(h, PAM_TTY,   tty);

	r = pam_authenticate(h, 0);
	if (r == PAM_SUCCESS)
		r = pam_acct_mgmt(h, 0);
	bool ok = (r == PAM_SUCCESS);
	if (!ok)
		fprintf(stderr, "janus: PAM auth for %s: %s\n", username,
			pam_strerror(h, r));

	pam_end(h, r);
	return ok;
}


// Screen lock: janus is the auth broker; app_server shows only the unlock
// app. The automatic sleep lock skips autologin users; a manual one doesn't.

static const int32	kMaxUnlockFailures = 5;
static const bigtime_t	kUnlockLockoutUsec = 30 * 1000000LL;


static bool
user_is_autologin(const char* username)
{
	if (username == NULL || *username == '\0')
		return false;

	char autoName[64] = "";
	FILE* alf = fopen("/etc/vos/autologin", "r");
	if (alf != NULL) {
		if (fgets(autoName, sizeof(autoName), alf) != NULL) {
			size_t len = strlen(autoName);
			while (len > 0 && (autoName[len - 1] == '\n'
					|| autoName[len - 1] == '\r'
					|| autoName[len - 1] == ' '
					|| autoName[len - 1] == '\t'))
				autoName[--len] = '\0';
		}
		fclose(alf);
	}
	return autoName[0] != '\0' && strcmp(autoName, username) == 0;
}


static bool
user_has_usable_password(const char* username)
{
	if (username == NULL || *username == '\0')
		return false;

	// Live ISO persona has no password.
	if (strcmp(username, "vos-live") == 0)
		return false;

	struct spwd* sp = getspnam(username);
	const char* hash = NULL;
	if (sp != NULL && sp->sp_pwdp != NULL)
		hash = sp->sp_pwdp;
	else {
		struct passwd* pw = getpwnam(username);
		if (pw != NULL && pw->pw_passwd != NULL)
			hash = pw->pw_passwd;
	}

	if (hash == NULL || hash[0] == '\0')
		return false;
	// Locked, never-usable, or unset markers.
	if (hash[0] == '!' || hash[0] == '*')
		return false;
	if (strcmp(hash, "x") == 0)
		return false;
	return true;
}


// janus sits outside the session namespace: the lookups that reach the
// session's app_server, polkit agent and locker go through the control port
// of that session's janus_session. The reply is allowed a little longer than
// the session's own two second sends.
static status_t
relay_to_session(int slot, BPrivate::KMessage& request,
	BPrivate::KMessage& answer)
{
	sSessionLock.Lock();
	char control[64];
	strlcpy(control, sSessions[slot].controlPort, sizeof(control));
	sSessionLock.Unlock();

	port_id port = control[0] != '\0' ? find_port(control) : -1;
	if (port < 0)
		return B_NO_INIT;

	status_t err = request.SendTo(port, -1, &answer, 3000000LL, 3000000LL,
		getpid());
	if (err != B_OK)
		return err;
	return (status_t)answer.What();
}


static bool
send_to_app_server(int slot, int32 what, bigtime_t /*timeout*/,
	int32 unlockTeam = -1)
{
	BPrivate::KMessage request(BPrivate::B_JANUS_SESSION_APP_SERVER);
	request.AddInt32("what", what);
	if (unlockTeam >= 0)
		request.AddInt32("team", unlockTeam);
	BPrivate::KMessage reply;
	return relay_to_session(slot, request, reply) == B_OK;
}


static bool
launch_unlock_app(int slot)
{
	sSessionLock.Lock();
	uid_t uid = sSessions[slot].uid;
	bool greeter = sSessions[slot].greeter;
	char user[64];
	strlcpy(user, sSessions[slot].user, sizeof(user));
	sSessionLock.Unlock();

	if (greeter || uid == (uid_t)-1 || user[0] == '\0')
		return false;

	BPrivate::KMessage request(BPrivate::B_JANUS_SESSION_UNLOCKER_START);
	BPrivate::KMessage reply;
	int32 pid = -1;
	if (relay_to_session(slot, request, reply) != B_OK
			|| reply.FindInt32("pid", &pid) != B_OK || pid <= 0)
		return false;

	sSessions[slot].unlockAppPid = (pid_t)pid;
	return true;
}


// Stop the locker when the lock didn't take.
static void
stop_unlock_app(int slot)
{
	sSessions[slot].unlockAppPid = -1;
	BPrivate::KMessage request(BPrivate::B_JANUS_SESSION_UNLOCKER_STOP);
	BPrivate::KMessage reply;
	relay_to_session(slot, request, reply);
}


static void
notify_session_lock_watchers(int slot)
{
	BPrivate::KMessage request(BPrivate::B_JANUS_SESSION_LOCK_NOTIFY);
	BPrivate::KMessage reply;
	relay_to_session(slot, request, reply);
}


// logind is the seat authority, and its hints are what loginctl reports
// for the login's session. janus runs outside that session, so ask for
// it by the pid of the janus_session that opened it via pam_systemd.
static void
set_session_hint(sd_bus* bus, const char* path, const char* member, bool value)
{
	sd_bus_error error = SD_BUS_ERROR_NULL;
	int r = sd_bus_call_method(bus, "org.freedesktop.login1", path,
		"org.freedesktop.login1.Session", member, &error, NULL, "b",
		value ? 1 : 0);
	if (r < 0)
		fprintf(stderr, "janus: %s(%d): %s\n", member, (int)value,
			error.message != NULL ? error.message : strerror(-r));
	sd_bus_error_free(&error);
}


static void
report_session_hints(int slot, bool locked)
{
	sSessionLock.Lock();
	pid_t sessionPid = sSessions[slot].pid;
	sSessionLock.Unlock();
	if (sessionPid <= 0)
		return;

	sd_bus* bus = NULL;
	if (sd_bus_open_system(&bus) < 0)
		return;

	const char* path = NULL;
	sd_bus_error error = SD_BUS_ERROR_NULL;
	sd_bus_message* reply = NULL;
	int r = sd_bus_call_method(bus, "org.freedesktop.login1",
		"/org/freedesktop/login1", "org.freedesktop.login1.Manager",
		"GetSessionByPID", &error, &reply, "u", (uint32_t)sessionPid);
	if (r >= 0)
		sd_bus_message_read(reply, "o", &path);
	else
		fprintf(stderr, "janus: GetSessionByPID(%d): %s\n",
			(int)sessionPid,
			error.message != NULL ? error.message : strerror(-r));
	sd_bus_message_unref(reply);
	sd_bus_error_free(&error);

	if (path != NULL) {
		set_session_hint(bus, path, "SetLockedHint", locked);
		// A locked session takes no input: logind should treat it as
		// idle too, or an idle timeout cannot see it.
		set_session_hint(bus, path, "SetIdleHint", locked);
	}
	sd_bus_flush_close_unref(bus);
}


// Locks a user session's screen; nothing to do when it is already locked.
static status_t
lock_session_slot(int slot, bool automatic)
{
	sSessionLock.Lock();
	char user[64];
	strlcpy(user, sSessions[slot].user, sizeof(user));
	bool locked = sSessions[slot].locked;
	sSessionLock.Unlock();

	if (locked)
		return B_OK;

	if (!user_has_usable_password(user)) {
		fprintf(stderr, "janus: lock skipped — %s has no password\n", user);
		return B_NOT_ALLOWED;
	}

	// Autologin users may lock by hand; only the automatic sleep lock
	// backs off so a suspend does not strand them at a password prompt.
	if (automatic && user_is_autologin(user)) {
		fprintf(stderr, "janus: auto-lock skipped — %s is autologin\n",
			user);
		return B_NOT_ALLOWED;
	}

	// Launch the locker first so app_server can be told its team; any
	// app can claim kPasswordWindowFeel, so feel alone is not identity.
	if (!launch_unlock_app(slot)) {
		fprintf(stderr, "janus: unlock app failed to launch\n");
		return B_ERROR;
	}

	if (!send_to_app_server(slot, B_SESSION_LOCK, 2000000LL,
			(int32)sSessions[slot].unlockAppPid)) {
		fprintf(stderr, "janus: app_server lock failed\n");
		// The locker is already up; stop it or it sits over an
		// unlocked desktop.
		stop_unlock_app(slot);
		return B_ERROR;
	}

	sSessions[slot].locked = true;
	sSessions[slot].unlockFailures = 0;
	sSessions[slot].unlockLockedUntil = 0;
	notify_session_lock_watchers(slot);
	report_session_hints(slot, true);
	return B_OK;
}


static void
handle_lock_session(BPrivate::KMessage& kmsg, uid_t sender_uid,
	pid_t sender_team)
{
	sSessionLock.Lock();
	int slot = session_for_sender(sender_uid, sender_team);
	uid_t sessionUid = slot >= 0 ? sSessions[slot].uid : (uid_t)-1;
	bool greeter = slot >= 0 ? sSessions[slot].greeter : true;
	sSessionLock.Unlock();

	bool allowed = sender_uid == 0 || sender_uid == sessionUid;
	if (slot < 0 || !allowed || greeter || sessionUid == (uid_t)-1) {
		fprintf(stderr, "janus: B_JANUS_LOCK_SESSION rejected from uid=%u "
			"(session uid=%u greeter=%d)\n",
			(unsigned)sender_uid, (unsigned)sessionUid, (int)greeter);
		BPrivate::KMessage reply(B_NOT_ALLOWED);
		kmsg.SendReply(&reply);
		return;
	}

	// Sleep path sets "automatic"; Deskbar's manual lock does not.
	bool automatic = false;
	kmsg.FindBool("automatic", &automatic);

	BPrivate::KMessage reply(lock_session_slot(slot, automatic));
	kmsg.SendReply(&reply);
}


static void
handle_unlock_auth(BPrivate::KMessage& kmsg, uid_t sender_uid,
	pid_t sender_team)
{
	sSessionLock.Lock();
	int slot = session_for_sender(sender_uid, sender_team);
	uid_t sessionUid = slot >= 0 ? sSessions[slot].uid : (uid_t)-1;
	bool greeter = slot >= 0 ? sSessions[slot].greeter : true;
	sSessionLock.Unlock();

	if (slot < 0 || sender_uid != sessionUid || greeter
			|| sessionUid == (uid_t)-1) {
		fprintf(stderr, "janus: B_JANUS_UNLOCK_AUTH rejected from uid=%u\n",
			(unsigned)sender_uid);
		BPrivate::KMessage reply(B_NOT_ALLOWED);
		kmsg.SendReply(&reply);
		return;
	}

	Session& session = sSessions[slot];
	if (!session.locked) {
		BPrivate::KMessage reply(B_NOT_ALLOWED);
		kmsg.SendReply(&reply);
		return;
	}

	bigtime_t now = system_time();
	if (session.unlockLockedUntil > now) {
		fprintf(stderr, "janus: unlock rate-limited\n");
		BPrivate::KMessage reply(B_PERMISSION_DENIED);
		kmsg.SendReply(&reply);
		return;
	}

	const char* user = NULL;
	const char* pass = NULL;
	if (kmsg.FindString("user", &user) != B_OK
			|| kmsg.FindString("password", &pass) != B_OK
			|| user == NULL || pass == NULL) {
		BPrivate::KMessage reply(B_BAD_VALUE);
		kmsg.SendReply(&reply);
		return;
	}

	// Unlock only accepts the session's own user.
	sSessionLock.Lock();
	char sessionUser[64];
	strlcpy(sessionUser, session.user, sizeof(sessionUser));
	sSessionLock.Unlock();
	if (strcmp(user, sessionUser) != 0) {
		explicit_bzero(const_cast<char*>(pass), strlen(pass));
		BPrivate::KMessage reply(B_PERMISSION_DENIED);
		kmsg.SendReply(&reply);
		return;
	}

	char tty[16];
	snprintf(tty, sizeof(tty), "tty%d", session.vt);
	bool ok = verify_password(user, pass, tty);
	explicit_bzero(const_cast<char*>(pass), strlen(pass));

	if (!ok) {
		session.unlockFailures++;
		if (session.unlockFailures >= kMaxUnlockFailures)
			session.unlockLockedUntil = system_time()
				+ kUnlockLockoutUsec
					* (session.unlockFailures - kMaxUnlockFailures + 1);
		fprintf(stderr, "janus: unlock auth failed for %s (failures=%d)\n",
			user, session.unlockFailures);
		BPrivate::KMessage reply(B_PERMISSION_DENIED);
		kmsg.SendReply(&reply);
		return;
	}

	session.unlockFailures = 0;
	session.unlockLockedUntil = 0;

	if (!send_to_app_server(slot, B_SESSION_UNLOCK, 2000000LL)) {
		BPrivate::KMessage reply(B_ERROR);
		kmsg.SendReply(&reply);
		return;
	}

	session.locked = false;
	report_session_hints(slot, false);
	printf("janus: session unlocked for %s\n", user);

	BPrivate::KMessage reply(B_OK);
	kmsg.SendReply(&reply);
}


static void
handle_locker_died(BPrivate::KMessage& kmsg, uid_t sender_uid,
	pid_t sender_team)
{
	sSessionLock.Lock();
	int slot = session_for_sender(sender_uid, sender_team);
	uid_t sessionUid = slot >= 0 ? sSessions[slot].uid : (uid_t)-1;
	sSessionLock.Unlock();

	// app_server (runs as the session user) or root may report this.
	if (slot < 0 || (sender_uid != sessionUid && sender_uid != 0))
		return;

	if (!sSessions[slot].locked)
		return;

	fprintf(stderr, "janus: locker died while locked; relaunching\n");
	if (!launch_unlock_app(slot))
		return;
	// New locker, new team: app_server must exempt only this one.
	send_to_app_server(slot, B_SESSION_LOCK, 2000000LL,
		(int32)sSessions[slot].unlockAppPid);
}


// A relaunched app_server comes up unlocked; replay the lock so the
// display and janus's auth state agree again.
static void
handle_app_server_restarted(BPrivate::KMessage& kmsg, uid_t sender_uid,
	pid_t sender_team)
{
	if (sender_uid != 0)
		return;

	sSessionLock.Lock();
	int slot = session_for_sender(sender_uid, sender_team);
	sSessionLock.Unlock();
	if (slot < 0 || !sSessions[slot].locked)
		return;

	fprintf(stderr, "janus: app_server restarted while locked; re-locking\n");
	// The locker survives a server death; launch_unlock_app() only
	// relaunches it if it died too.
	if (launch_unlock_app(slot))
		send_to_app_server(slot, B_SESSION_LOCK, 2000000LL,
			(int32)sSessions[slot].unlockAppPid);
}


static void
copy_attributes(int srcFd, int dstFd)
{
	ssize_t listSize = flistxattr(srcFd, NULL, 0);
	if (listSize <= 0)
		return;

	char* names = (char*)malloc(listSize);
	if (names == NULL)
		return;

	listSize = flistxattr(srcFd, names, listSize);
	if (listSize <= 0) {
		free(names);
		return;
	}

	static const char kPrefix[] = "user.beos.";
	for (ssize_t i = 0; i < listSize; i += strlen(names + i) + 1) {
		const char* name = names + i;
		if (strncmp(name, kPrefix, sizeof(kPrefix) - 1) != 0)
			continue;

		ssize_t size = fgetxattr(srcFd, name, NULL, 0);
		if (size < 0)
			continue;

		char* value = (char*)malloc(size > 0 ? size : 1);
		if (value == NULL)
			continue;
		if (fgetxattr(srcFd, name, value, size) == size)
			fsetxattr(dstFd, name, value, size, 0);
		free(value);
	}

	free(names);
}


// Root creates these files inside a directory the user controls, so every
// step is relative to a descriptor and refuses symbolic links.
static int
open_dir_at(int parentFd, const char* name, uid_t uid, gid_t gid)
{
	if (mkdirat(parentFd, name, 0755) < 0 && errno != EEXIST)
		return -1;

	int fd = openat(parentFd, name,
		O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0)
		return -1;

	if (fchown(fd, uid, gid) < 0) { /* best effort */ }
	return fd;
}


static void
copy_settings_file(const char* srcPath, int dstDirFd, const char* fileName,
	uid_t uid, gid_t gid)
{
	int src = open(srcPath, O_RDONLY | O_CLOEXEC);
	if (src < 0)
		return;

	int dst = openat(dstDirFd, fileName,
		O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0644);
	if (dst < 0) {
		close(src);
		return;
	}

	// A hard link to someone else's file must not be truncated.
	struct stat st;
	if (fstat(dst, &st) < 0 || !S_ISREG(st.st_mode) || st.st_nlink != 1
		|| ftruncate(dst, 0) < 0) {
		close(src);
		close(dst);
		return;
	}

	char buf[8192];
	ssize_t n;
	while ((n = read(src, buf, sizeof(buf))) > 0) {
		ssize_t off = 0;
		while (off < n) {
			ssize_t w = write(dst, buf + off, n - off);
			if (w < 0) { if (errno == EINTR) continue; goto done; }
			off += w;
		}
	}
done:
	copy_attributes(src, dst);
	close(src);
	if (fchown(dst, uid, gid) < 0) { /* best effort */ }
	close(dst);
}


static void
seed_user_settings_from_preauth(const char* userHome, uid_t uid, gid_t gid)
{
	if (userHome == NULL || userHome[0] == '\0')
		return;

	int homeFd = open(userHome,
		O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (homeFd < 0)
		return;

	int configFd = open_dir_at(homeFd, "config", uid, gid);
	close(homeFd);
	if (configFd < 0)
		return;

	int settingsFd = open_dir_at(configFd, "settings", uid, gid);
	close(configFd);
	if (settingsFd < 0)
		return;

	static const char* kSrcDir = "/system/login/config/settings";

	static const struct {
		const char*	subDir;		// relative to settings/, "" for none
		const char*	name;
	} kFiles[] = {
		{ "",		"Locale settings" },
		{ "",		"Key_map" },
		{ "input",	"layout" },
		{ "input",	"xkb_layout" },
	};

	for (size_t i = 0; i < sizeof(kFiles) / sizeof(kFiles[0]); i++) {
		char src[PATH_MAX];
		int dirFd = settingsFd;

		if (kFiles[i].subDir[0] != '\0') {
			snprintf(src, sizeof(src), "%s/%s/%s", kSrcDir,
				kFiles[i].subDir, kFiles[i].name);
			dirFd = open_dir_at(settingsFd, kFiles[i].subDir, uid, gid);
			if (dirFd < 0)
				continue;
		} else
			snprintf(src, sizeof(src), "%s/%s", kSrcDir, kFiles[i].name);

		copy_settings_file(src, dirFd, kFiles[i].name, uid, gid);
		if (dirFd != settingsFd)
			close(dirFd);
	}

	close(settingsFd);
}


static void
jdbg(const char* fmt, ...)
{
	// janus.service's stderr is the journal; keep the monotonic stamp so
	// ordering against the servers' own lines stays visible.
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	fprintf(stderr, "[%ld.%03ld] ", (long)ts.tv_sec, ts.tv_nsec / 1000000);
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
	fflush(stderr);
}


static pid_t
fork_janus_session(const char* user, bool greeter, int vt, bool activate)
{
	pid_t pid = fork();
	if (pid < 0) {
		fprintf(stderr, "janus: fork(janus_session) for %s: %s\n",
			user, strerror(errno));
		return -1;
	}
	if (pid == 0) {
		setenv("JANUS_SESSION_USER", user, 1);
		if (greeter)
			setenv("JANUS_SESSION_GREETER", "1", 1);
		else
			unsetenv("JANUS_SESSION_GREETER");
		char vtText[16];
		snprintf(vtText, sizeof(vtText), "%d", vt);
		setenv("JANUS_SESSION_VT", vtText, 1);
		if (activate)
			setenv("JANUS_SESSION_ACTIVATE", "1", 1);
		else
			unsetenv("JANUS_SESSION_ACTIVATE");
		// argv is repeated here only so janus_session has room to rewrite
		// its process title into /proc/<pid>/cmdline.
		execl("/system/servers/janus_session", "janus_session", user,
			greeter ? "greeter" : "session", NULL);
		fprintf(stderr, "janus: execl(janus_session) failed: %s\n",
			strerror(errno));
		_exit(127);
	}
	printf("janus: forked janus_session pid=%d for %s (greeter=%d vt=%d)\n",
		(int)pid, user, (int)greeter, vt);
	return pid;
}


static void
terminate_and_wait_session(pid_t pid)
{
	if (pid <= 0)
		return;

	kill(pid, SIGTERM);
	for (int wait_ms = 0; wait_ms < 5000; wait_ms += 20) {
		int status = 0;
		pid_t r = waitpid(pid, &status, WNOHANG);
		if (r == pid || (r < 0 && errno == ECHILD))
			return;
		usleep(20 * 1000);
	}
	fprintf(stderr, "janus: janus_session pid=%d slow to exit; SIGKILL\n",
		(int)pid);
	kill(pid, SIGKILL);
	waitpid(pid, NULL, 0);
}


// Ends whatever still runs as a uid once its session is gone: a
// janus_session killed outright leaves its servers behind.
static void
kill_uid_processes(uid_t uid)
{
	for (int round = 0; round < 2; round++) {
		DIR* proc = opendir("/proc");
		if (proc == NULL)
			return;
		int found = 0;
		while (struct dirent* entry = readdir(proc)) {
			char* end;
			pid_t pid = (pid_t)strtol(entry->d_name, &end, 10);
			if (*end != '\0' || pid <= 1)
				continue;
			char path[64];
			snprintf(path, sizeof(path), "/proc/%d", (int)pid);
			struct stat st;
			if (stat(path, &st) != 0 || st.st_uid != uid)
				continue;
			kill(pid, round == 0 ? SIGTERM : SIGKILL);
			found++;
		}
		closedir(proc);
		if (found == 0)
			return;
		if (round == 0)
			usleep(500 * 1000);
	}
}


// A dead login's ports must not survive into the next one's
// B_GET_LAUNCH_DATA answers.
static void
purge_session_apps(int slot)
{
	sAppsLock.Lock();
	sSessions[slot].appCount = 0;
	sAppsLock.Unlock();
}


// Brings a VT to the foreground through logind, which pauses the session on
// the one being left. Falls back to the console ioctl.
static void
activate_vt(int vt)
{
	sd_bus* bus = NULL;
	if (sd_bus_open_system(&bus) >= 0) {
		sd_bus_error error = SD_BUS_ERROR_NULL;
		int r = sd_bus_call_method(bus, "org.freedesktop.login1",
			"/org/freedesktop/login1/seat/seat0",
			"org.freedesktop.login1.Seat", "SwitchTo", &error, NULL, "u",
			(uint32_t)vt);
		if (r < 0)
			fprintf(stderr, "janus: SwitchTo(%d): %s\n", vt,
				error.message != NULL ? error.message : strerror(-r));
		sd_bus_error_free(&error);
		sd_bus_flush_close_unref(bus);
		if (r >= 0)
			return;
	}

	int fd = open("/dev/tty0", O_RDWR | O_NOCTTY | O_CLOEXEC);
	if (fd < 0)
		return;
	if (ioctl(fd, VT_ACTIVATE, vt) < 0)
		fprintf(stderr, "janus: VT_ACTIVATE(%d): %s\n", vt, strerror(errno));
	close(fd);
}


struct SessionOp {
	enum Kind { kAdd, kRemove, kSwitch };
	Kind kind;
	int  slot;
	bool flag;			// kAdd: switch to it; kRemove: still running
};


// Starts the janus_session for a slot reserved by reserve_session().
static void
start_reserved_session(int slot, bool activate)
{
	sSessionLock.Lock();
	char user[64];
	strlcpy(user, sSessions[slot].user, sizeof(user));
	bool greeter = sSessions[slot].greeter;
	int vt = sSessions[slot].vt;
	sSessionLock.Unlock();

	pid_t pid = fork_janus_session(user, greeter, vt, activate);

	sSessionLock.Lock();
	if (pid < 0)
		session_init(sSessions[slot]);
	else {
		sSessions[slot].pid = pid;
		if (activate || !sSessions[sCurrentSession].used
				|| sSessions[sCurrentSession].removing)
			sCurrentSession = slot;
	}
	sSessionLock.Unlock();
	if (pid < 0)
		purge_session_apps(slot);
}


// Takes a free slot and VT for a login; -1 when none is left. A greeter
// asked for twice is not started twice.
static int
reserve_session(const char* user, bool greeter)
{
	struct passwd* pw = getpwnam(user);

	sSessionLock.Lock();
	int slot = -1;
	if (!greeter || greeter_session() < 0)
		slot = free_session_slot();
	int vt = slot >= 0 ? free_session_vt(greeter) : -1;
	if (slot >= 0 && vt >= 0) {
		Session& s = sSessions[slot];
		session_init(s);
		s.used = true;
		s.greeter = greeter;
		s.vt = vt;
		strlcpy(s.user, user, sizeof(s.user));
		if (pw != NULL) {
			strlcpy(s.home, pw->pw_dir, sizeof(s.home));
			s.uid = pw->pw_uid;
			s.gid = pw->pw_gid;
		}
	} else
		slot = -1;
	sSessionLock.Unlock();
	return slot;
}


// Ends one session and frees its slot. When it was the one on screen, the
// greeter takes over (started if it is not running).
static void
remove_session(int slot, bool alive)
{
	sSessionLock.Lock();
	Session& s = sSessions[slot];
	if (!s.used || s.removing) {
		sSessionLock.Unlock();
		return;
	}
	s.removing = true;
	pid_t pid = s.pid;
	bool wasCurrent = slot == sCurrentSession;
	bool wasGreeter = s.greeter;
	int greeterSlot = greeter_session();
	int greeterVt = greeterSlot >= 0 ? sSessions[greeterSlot].vt : -1;
	sSessionLock.Unlock();

	// Leave first so the seat is handed over while the session is alive.
	if (alive && wasCurrent && greeterVt >= 0 && !sShuttingDown) {
		activate_vt(greeterVt);
		usleep(300 * 1000);
	}

	terminate_and_wait_session(pid);
	purge_session_apps(slot);
	if (wasGreeter) {
		struct passwd* vl = getpwnam("vos_login");
		if (vl != NULL && vl->pw_uid != 0)
			kill_uid_processes(vl->pw_uid);
	}

	sSessionLock.Lock();
	session_init(sSessions[slot]);
	if (wasCurrent && greeterSlot >= 0)
		sCurrentSession = greeterSlot;
	sSessionLock.Unlock();

	if (sShuttingDown || !wasCurrent || wasGreeter)
		return;

	if (greeterSlot < 0) {
		int fresh = reserve_session("vos_login", true);
		if (fresh >= 0)
			start_reserved_session(fresh, true);
	} else if (!alive)
		activate_vt(greeterVt);
}


static void*
session_op_thread(void* arg)
{
	SessionOp* op = (SessionOp*)arg;

	if (op->kind == SessionOp::kAdd)
		start_reserved_session(op->slot, op->flag);
	else if (op->kind == SessionOp::kRemove)
		remove_session(op->slot, op->flag);
	else {
		sSessionLock.Lock();
		int vt = sSessions[op->slot].vt;
		sSessionLock.Unlock();
		activate_vt(vt);
		sSessionLock.Lock();
		if (sSessions[op->slot].used)
			sCurrentSession = op->slot;
		sSessionLock.Unlock();
	}

	// The greeter only runs while it is on screen: once a user session
	// has the seat, end it. Logout and switching start a new one.
	if (op->kind != SessionOp::kRemove) {
		sSessionLock.Lock();
		const Session& target = sSessions[op->slot];
		bool userOnScreen = target.used && !target.greeter
			&& target.pid >= 0 && sCurrentSession == op->slot;
		int greeterSlot = greeter_session();
		sSessionLock.Unlock();
		if (userOnScreen && greeterSlot >= 0)
			remove_session(greeterSlot, true);
	}

	delete op;
	return NULL;
}


// Session changes run off the launch thread: they wait on processes.
static void
spawn_session_op(SessionOp::Kind kind, int slot, bool flag)
{
	SessionOp* op = new SessionOp();
	op->kind = kind;
	op->slot = slot;
	op->flag = flag;

	pthread_t th;
	if (pthread_create(&th, NULL, session_op_thread, op) != 0) {
		fprintf(stderr, "janus: session_op_thread: %s\n", strerror(errno));
		delete op;
		return;
	}
	pthread_detach(th);
}


// True when the sender is the greeter's user or root.
static bool
sender_is_greeter(uid_t sender_uid)
{
	if (sender_uid == 0)
		return true;
	sSessionLock.Lock();
	int g = greeter_session();
	bool ok = g >= 0 && sSessions[g].uid == sender_uid;
	sSessionLock.Unlock();
	return ok;
}


static void
handle_list_sessions(BPrivate::KMessage& kmsg, uid_t sender_uid)
{
	if (!sender_is_greeter(sender_uid)) {
		BPrivate::KMessage reply(B_NOT_ALLOWED);
		kmsg.SendReply(&reply);
		return;
	}

	BPrivate::KMessage reply(B_OK);
	sSessionLock.Lock();
	for (int i = 0; i < JANUS_MAX_SESSIONS; i++) {
		if (sSessions[i].used && !sSessions[i].removing
				&& !sSessions[i].greeter && sSessions[i].pid > 0)
			reply.AddString("user", sSessions[i].user);
	}
	sSessionLock.Unlock();
	kmsg.SendReply(&reply);
}


static void
handle_switch_to_session(BPrivate::KMessage& kmsg, uid_t sender_uid)
{
	const char* user = NULL;
	if (!sender_is_greeter(sender_uid)) {
		BPrivate::KMessage reply(B_NOT_ALLOWED);
		kmsg.SendReply(&reply);
		return;
	}
	if (kmsg.FindString("user", &user) != B_OK || user == NULL) {
		BPrivate::KMessage reply(B_BAD_VALUE);
		kmsg.SendReply(&reply);
		return;
	}

	sSessionLock.Lock();
	int slot = -1;
	for (int i = 0; i < JANUS_MAX_SESSIONS; i++) {
		if (sSessions[i].used && !sSessions[i].removing
				&& !sSessions[i].greeter && sSessions[i].pid > 0
				&& strcmp(sSessions[i].user, user) == 0)
			slot = i;
	}
	sSessionLock.Unlock();

	if (slot < 0) {
		BPrivate::KMessage reply(B_NAME_NOT_FOUND);
		kmsg.SendReply(&reply);
		return;
	}

	// The session's own lock screen takes over on arrival.
	// A session that cannot be locked has no password to protect it.
	status_t status = lock_session_slot(slot, false);
	if (status == B_NOT_ALLOWED)
		status = B_OK;
	BPrivate::KMessage reply(status);
	kmsg.SendReply(&reply);
	if (status == B_OK)
		spawn_session_op(SessionOp::kSwitch, slot, false);
}


static void
handle_switch_user(BPrivate::KMessage& kmsg, uid_t sender_uid,
	pid_t sender_team)
{
	sSessionLock.Lock();
	int slot = session_for_sender(sender_uid, sender_team);
	uid_t sessionUid = slot >= 0 ? sSessions[slot].uid : (uid_t)-1;
	bool greeter = slot >= 0 ? sSessions[slot].greeter : true;
	sSessionLock.Unlock();

	bool allowed = sender_uid == 0 || sender_uid == sessionUid;
	if (slot < 0 || !allowed || greeter || sessionUid == (uid_t)-1) {
		fprintf(stderr, "janus: B_JANUS_SWITCH_USER rejected from uid=%u\n",
			(unsigned)sender_uid);
		BPrivate::KMessage reply(B_NOT_ALLOWED);
		kmsg.SendReply(&reply);
		return;
	}

	// A session that cannot be locked has no password to protect it.
	status_t status = lock_session_slot(slot, false);
	if (status != B_OK && status != B_NOT_ALLOWED) {
		BPrivate::KMessage reply(status);
		kmsg.SendReply(&reply);
		return;
	}

	sSessionLock.Lock();
	int greeterSlot = greeter_session();
	sSessionLock.Unlock();

	if (greeterSlot >= 0)
		spawn_session_op(SessionOp::kSwitch, greeterSlot, false);
	else {
		int fresh = reserve_session("vos_login", true);
		if (fresh < 0) {
			BPrivate::KMessage reply(B_BUSY);
			kmsg.SendReply(&reply);
			return;
		}
		spawn_session_op(SessionOp::kAdd, fresh, true);
	}

	BPrivate::KMessage reply(B_OK);
	kmsg.SendReply(&reply);
}


static volatile bool sShutdownInFlight = false;


static void*
logind_watch_thread(void* /*arg*/)
{
	sd_bus* bus = NULL;
	if (sd_bus_open_system(&bus) < 0)
		return NULL;

	sd_bus_match_signal(bus, NULL, "org.freedesktop.login1",
		"/org/freedesktop/login1", "org.freedesktop.login1.Manager",
		"PrepareForShutdown", NULL, NULL);

	while (sRunning) {
		sd_bus_message* m = NULL;
		int r = sd_bus_process(bus, &m);
		if (r < 0)
			break;
		if (m != NULL) {
			const char* member = sd_bus_message_get_member(m);
			int active = 0;
			if (member != NULL
					&& strcmp(member, "PrepareForShutdown") == 0
					&& sd_bus_message_read(m, "b", &active) >= 0
					&& active != 0) {
				sShutdownInFlight = true;
			}
			sd_bus_message_unref(m);
		}
		if (r == 0)
			sd_bus_wait(bus, UINT64_MAX);
	}
	sd_bus_unref(bus);
	return NULL;
}


// Follows VT changes janus did not make (Ctrl+Alt+Fn, chvt).
static void*
active_vt_watch_thread(void* /*arg*/)
{
	int fd = open("/sys/class/tty/tty0/active", O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return NULL;

	while (sRunning) {
		char buf[32];
		lseek(fd, 0, SEEK_SET);
		ssize_t len = read(fd, buf, sizeof(buf) - 1);
		if (len > 3) {
			buf[len] = '\0';
			int vt = atoi(buf + 3);
			sSessionLock.Lock();
			int slot = session_by_vt(vt);
			if (slot >= 0 && !sSessions[slot].removing)
				sCurrentSession = slot;
			sSessionLock.Unlock();
		}

		struct pollfd pfd = { fd, POLLPRI | POLLERR, 0 };
		poll(&pfd, 1, 2000);
	}
	close(fd);
	return NULL;
}


static void
handle_switch_vt(BPrivate::KMessage& kmsg, uid_t sender_uid,
	pid_t sender_team)
{
	int32 vt = 0;
	if (kmsg.FindInt32("vt", &vt) != B_OK || vt < 1 || vt > 63) {
		BPrivate::KMessage reply(B_BAD_VALUE);
		kmsg.SendReply(&reply);
		return;
	}

	sSessionLock.Lock();
	int slot = session_for_sender(sender_uid, sender_team);
	bool allowed = slot >= 0 && sender_uid == sSessions[slot].uid;
	char controlPort[64] = "";
	if (slot >= 0)
		strlcpy(controlPort, sSessions[slot].controlPort,
			sizeof(controlPort));
	sSessionLock.Unlock();

	if (!allowed) {
		fprintf(stderr, "janus: B_JANUS_SWITCH_VT rejected from uid=%u\n",
			(unsigned)sender_uid);
		BPrivate::KMessage reply(B_NOT_ALLOWED);
		kmsg.SendReply(&reply);
		return;
	}
	if (controlPort[0] == '\0') {
		BPrivate::KMessage reply(B_NO_INIT);
		kmsg.SendReply(&reply);
		return;
	}

	port_id port = find_port(controlPort);
	if (port < 0) {
		BPrivate::KMessage reply(B_NO_INIT);
		kmsg.SendReply(&reply);
		return;
	}

	jdbg("handle_switch_vt() relaying vt=%d to %s", (int)vt, controlPort);

	BPrivate::KMessage relay(BPrivate::B_JANUS_SWITCH_VT);
	relay.AddInt32("vt", vt);
	BPrivate::KMessage relayReply;
	status_t err = relay.SendTo(port, -1, &relayReply, 2000000LL, 2000000LL,
		getpid());

	if (err == B_OK && relayReply.What() == B_OK) {
		sSessionLock.Lock();
		int target = session_by_vt((int)vt);
		if (target >= 0 && !sSessions[target].removing)
			sCurrentSession = target;
		sSessionLock.Unlock();
	}

	BPrivate::KMessage reply(err == B_OK ? relayReply.What() : B_ERROR);
	kmsg.SendReply(&reply);
}


static bool
udev_is_joystick(const char* devPath)
{
	struct stat st;
	if (stat(devPath, &st) < 0 || !S_ISCHR(st.st_mode))
		return false;
	char file[PATH_MAX];
	snprintf(file, sizeof(file), "/run/udev/data/c%u:%u",
		major(st.st_rdev), minor(st.st_rdev));
	FILE* f = fopen(file, "re");
	if (f == NULL)
		return false;
	char line[512];
	bool joystick = false;
	while (fgets(line, sizeof(line), f) != NULL) {
		if (strcmp(line, "E:ID_INPUT_JOYSTICK=1\n") == 0) {
			joystick = true;
			break;
		}
	}
	fclose(f);
	return joystick;
}


// A hidraw node qualifies when udev tags it as a joystick, or when an
// input node of the same HID device is tagged.
static bool
hidraw_is_joystick(const char* path)
{
	if (udev_is_joystick(path))
		return true;

	char sysPath[PATH_MAX];
	snprintf(sysPath, sizeof(sysPath), "/sys/class/hidraw/%s/device/input",
		path + 5);
	DIR* dir = opendir(sysPath);
	if (dir == NULL)
		return false;
	bool joystick = false;
	struct dirent* entry;
	while (!joystick && (entry = readdir(dir)) != NULL) {
		if (strncmp(entry->d_name, "input", 5) != 0)
			continue;
		char inputPath[PATH_MAX];
		snprintf(inputPath, sizeof(inputPath), "%s/%s", sysPath,
			entry->d_name);
		DIR* inputDir = opendir(inputPath);
		if (inputDir == NULL)
			continue;
		struct dirent* node;
		while (!joystick && (node = readdir(inputDir)) != NULL) {
			if (strncmp(node->d_name, "event", 5) != 0)
				continue;
			char devPath[PATH_MAX];
			snprintf(devPath, sizeof(devPath), "/dev/input/%s", node->d_name);
			joystick = udev_is_joystick(devPath);
		}
		closedir(inputDir);
	}
	closedir(dir);
	return joystick;
}


// uinput goes to input_server only.
static bool
peer_is_input_server(pid_t pid)
{
	char link[64];
	snprintf(link, sizeof(link), "/proc/%d/exe", (int)pid);
	char exe[PATH_MAX];
	ssize_t length = readlink(link, exe, sizeof(exe) - 1);
	if (length <= 0)
		return false;
	exe[length] = '\0';
	return strcmp(exe, "/system/servers/input_server") == 0;
}


// Hands uinput (input_server only), joystick hidraw and joystick event
// nodes to the session user for clients that missed the uaccess ACL.
// Nothing else may pass.
static bool
input_device_path_allowed(const char* path, bool checkJoystick, pid_t peer)
{
	if (path == NULL)
		return false;

	if (strcmp(path, "/dev/uinput") == 0)
		return peer_is_input_server(peer);

	size_t len = strlen(path);
	if (strncmp(path, "/dev/hidraw", 11) == 0) {
		for (size_t i = 11; i < len; i++) {
			if (path[i] < '0' || path[i] > '9')
				return false;
		}
		return len > 11 && hidraw_is_joystick(path);
	}

	if (strncmp(path, "/dev/input/event", 16) != 0)
		return false;
	for (size_t i = 16; i < len; i++) {
		if (path[i] < '0' || path[i] > '9')
			return false;
	}
	if (len <= 16)
		return false;
	if (!checkJoystick)
		return true;

	// Only controllers, never arbitrary evdev nodes.
	int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return false;
	unsigned char bits[(KEY_MAX + 7) / 8];
	memset(bits, 0, sizeof(bits));
	bool joystick = false;
	if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(bits)), bits) >= 0) {
		joystick = (bits[BTN_JOYSTICK / 8] & (1 << (BTN_JOYSTICK % 8)))
			|| (bits[BTN_GAMEPAD / 8] & (1 << (BTN_GAMEPAD % 8)));
	}
	close(fd);
	return joystick;
}


static void
handle_input_open(int client)
{
	// A silent client must not stall the bridge.
	struct timeval timeout = { 2, 0 };
	setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));

	char request[PATH_MAX + 8];
	ssize_t size = read(client, request, sizeof(request) - 1);
	if (size <= 0)
		return;
	request[size] = '\0';

	if (strncmp(request, "OPEN ", 5) != 0)
		return;
	char* path = request + 5;
	char* newline = strchr(path, '\n');
	if (newline != NULL)
		*newline = '\0';

	struct ucred cred;
	socklen_t credSize = sizeof(cred);
	if (getsockopt(client, SOL_SOCKET, SO_PEERCRED, &cred, &credSize) < 0)
		return;

	bool allowed = false;
	sSessionLock.Lock();
	int peerSlot = session_by_uid(cred.uid);
	allowed = peerSlot >= 0 && sSessions[peerSlot].pid >= 0
		&& !sSessions[peerSlot].greeter;
	sSessionLock.Unlock();
	if (!allowed) {
		jdbg("input open rejected: peer uid=%u", (unsigned)cred.uid);
		char deny = 'E';
		send(client, &deny, 1, MSG_NOSIGNAL);
		return;
	}

	if (!input_device_path_allowed(path, true, cred.pid)) {
		char deny = 'E';
		send(client, &deny, 1, MSG_NOSIGNAL);
		return;
	}

	int fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) {
		char deny = 'E';
		send(client, &deny, 1, MSG_NOSIGNAL);
		return;
	}

	char ok = 'K';
	struct iovec iov = { &ok, 1 };
	struct msghdr msg;
	memset(&msg, 0, sizeof(msg));
	msg.msg_iov = &iov;
	msg.msg_iovlen = 1;
	char control[CMSG_SPACE(sizeof(int))];
	memset(control, 0, sizeof(control));
	msg.msg_control = control;
	msg.msg_controllen = sizeof(control);
	struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg);
	cmsg->cmsg_level = SOL_SOCKET;
	cmsg->cmsg_type = SCM_RIGHTS;
	cmsg->cmsg_len = CMSG_LEN(sizeof(int));
	memcpy(CMSG_DATA(cmsg), &fd, sizeof(int));

	if (sendmsg(client, &msg, MSG_NOSIGNAL) < 0)
		jdbg("input open: sendmsg failed: %s", strerror(errno));
	close(fd);
}


static void*
input_device_socket_thread(void*)
{
	// /run/vos is root-only, clients need a traversable directory.
	const char* socketPath = "/run/vos-input/janus.sock";
	mkdir("/run/vos-input", 0755);

	int server = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (server < 0)
		return NULL;

	struct sockaddr_un address;
	memset(&address, 0, sizeof(address));
	address.sun_family = AF_UNIX;
	strlcpy(address.sun_path, socketPath, sizeof(address.sun_path));
	unlink(socketPath);

	if (bind(server, (struct sockaddr*)&address, sizeof(address)) < 0
		|| listen(server, 8) < 0) {
		fprintf(stderr, "janus: input socket %s: %s\n", socketPath,
			strerror(errno));
		close(server);
		return NULL;
	}

	// Access is checked with SO_PEERCRED, not the mode.
	chmod(socketPath, 0666);
	jdbg("input device socket at %s", socketPath);

	while (sRunning) {
		struct pollfd pollFd = { server, POLLIN, 0 };
		int ready = poll(&pollFd, 1, 500);
		if (ready <= 0)
			continue;

		int client = accept4(server, NULL, NULL, SOCK_CLOEXEC);
		if (client < 0)
			continue;
		handle_input_open(client);
		close(client);
	}

	close(server);
	unlink(socketPath);
	return NULL;
}


static void
handle_logout(BPrivate::KMessage& kmsg, uid_t sender_uid, pid_t sender_team)
{
	sSessionLock.Lock();
	int slot = session_for_sender(sender_uid, sender_team);
	uid_t sessionUid = slot >= 0 ? sSessions[slot].uid : (uid_t)-1;
	bool  greeter    = slot >= 0 ? sSessions[slot].greeter : true;
	sSessionLock.Unlock();

	jdbg("handle_logout() ENTER sender_uid=%u session_uid=%u shutdownInFlight=%d",
		(unsigned)sender_uid, (unsigned)sessionUid, (int)sShutdownInFlight);
	printf("janus: B_JANUS_LOGOUT received from uid=%u (session uid=%u)\n",
		(unsigned)sender_uid, (unsigned)sessionUid);

	if (slot < 0 || greeter || sessionUid == (uid_t)-1
			|| sender_uid != sessionUid) {
		fprintf(stderr, "janus: B_JANUS_LOGOUT rejected sender_uid=%u "
			"(session uid=%u)\n",
			(unsigned)sender_uid, (unsigned)sessionUid);
		BPrivate::KMessage reply(B_NOT_ALLOWED);
		kmsg.SendReply(&reply);
		return;
	}

	if (sShutdownInFlight) {
		fprintf(stderr, "janus: B_JANUS_LOGOUT ignored (shutdown in flight)\n");
		BPrivate::KMessage reply(B_BUSY);
		kmsg.SendReply(&reply);
		return;
	}

	printf("janus: LOGOUT — tearing down session for uid=%u\n",
		(unsigned)sessionUid);

	BPrivate::KMessage reply(B_OK);
	kmsg.SendReply(&reply);

	spawn_session_op(SessionOp::kRemove, slot, true);
}


static void
handle_login_ok(BPrivate::KMessage& kmsg, uid_t sender_uid)
{
	struct passwd* vl = getpwnam("vos_login");
	uid_t allowed = (vl != NULL) ? vl->pw_uid : (uid_t)-1;
	if (allowed == (uid_t)-1 || sender_uid != allowed) {
		fprintf(stderr, "janus: B_JANUS_LOGIN_OK rejected from uid=%u "
			"(expected vos_login=%u)\n",
			(unsigned)sender_uid, (unsigned)allowed);
		BPrivate::KMessage reply(B_NOT_ALLOWED);
		kmsg.SendReply(&reply);
		return;
	}

	const char* user = NULL;
	if (kmsg.FindString("user", &user) != B_OK || user == NULL) {
		BPrivate::KMessage reply(B_BAD_VALUE);
		kmsg.SendReply(&reply);
		return;
	}

	const char* mode = NULL;
	bool livePath = kmsg.FindString("mode", &mode) == B_OK
		&& mode != NULL && strcmp(mode, "live") == 0
		&& strcmp(user, "vos-live") == 0;

	if (livePath) {
		if (!is_live_persona_allowed()) {
			fprintf(stderr, "janus: live LOGIN_OK refused — persona "
				"not enabled on this root\n");
			BPrivate::KMessage reply(B_NOT_ALLOWED);
			kmsg.SendReply(&reply);
			return;
		}
	} else {
		bigtime_t now = system_time();
		if (sAuthenticatedUser[0] == '\0'
				|| strcmp(sAuthenticatedUser, user) != 0
				|| (now - sAuthenticatedAt) > kAuthWindowUsec) {
			fprintf(stderr, "janus: LOGIN_OK for %s without matching "
				"AUTH\n", user);
			sAuthenticatedUser[0] = '\0';
			sAuthenticatedAt = 0;
			BPrivate::KMessage reply(B_NOT_ALLOWED);
			kmsg.SendReply(&reply);
			return;
		}
		sAuthenticatedUser[0] = '\0';
		sAuthenticatedAt = 0;
	}

	struct passwd* pw = getpwnam(user);
	if (pw == NULL) {
		fprintf(stderr, "janus: LOGIN_OK for unknown user %s\n", user);
		BPrivate::KMessage reply(B_NAME_NOT_FOUND);
		kmsg.SendReply(&reply);
		return;
	}
	if (!is_graphical_login_allowed(pw)) {
		fprintf(stderr, "janus: LOGIN_OK refused for %s (root/system)\n", user);
		BPrivate::KMessage reply(B_NOT_ALLOWED);
		kmsg.SendReply(&reply);
		return;
	}

	const char* blocker = restricted_session_blocker(user);
	if (blocker != NULL) {
		fprintf(stderr, "janus: LOGIN_OK refused for %s: %s\n", user,
			blocker);
		BPrivate::KMessage reply(B_NOT_ALLOWED);
		reply.AddString("error", blocker);
		kmsg.SendReply(&reply);
		return;
	}

	sSessionLock.Lock();
	int existing = session_by_uid(pw->pw_uid);
	bool busy = existing >= 0
		&& (sSessions[existing].pid < 0 || sSessions[existing].removing);
	bool full = existing < 0
		&& user_session_count() >= JANUS_MAX_USER_SESSIONS;
	sSessionLock.Unlock();

	if (busy || full) {
		fprintf(stderr, "janus: LOGIN_OK for %s refused (%s)\n", user,
			full ? "too many sessions" : "session still starting");
		BPrivate::KMessage reply(B_BUSY);
		reply.AddString("error", full ? "Too many sessions are open."
			: "The session is still starting.");
		kmsg.SendReply(&reply);
		return;
	}

	if (existing >= 0) {
		printf("janus: LOGIN_OK — %s already has a session; switching\n",
			user);
		BPrivate::KMessage reply(B_OK);
		kmsg.SendReply(&reply);
		spawn_session_op(SessionOp::kSwitch, existing, false);
		return;
	}

	printf("janus: LOGIN_OK — starting session for %s (uid=%u)\n",
		user, (unsigned)pw->pw_uid);

	seed_user_settings_from_preauth(pw->pw_dir, pw->pw_uid, pw->pw_gid);

	int slot = reserve_session(user, false);
	if (slot < 0) {
		BPrivate::KMessage reply(B_BUSY);
		reply.AddString("error", "No free session slot or VT.");
		kmsg.SendReply(&reply);
		return;
	}

	BPrivate::KMessage reply(B_OK);
	kmsg.SendReply(&reply);

	spawn_session_op(SessionOp::kAdd, slot, true);
}


static void
handle_auth_request(BPrivate::KMessage& kmsg, uid_t sender_uid)
{
	struct passwd* vl = getpwnam("vos_login");
	uid_t allowed = (vl != NULL) ? vl->pw_uid : (uid_t)-1;
	if (allowed == (uid_t)-1 || sender_uid != allowed) {
		fprintf(stderr, "janus: B_JANUS_AUTH_REQUEST rejected from uid=%u "
			"(expected vos_login=%u)\n",
			(unsigned)sender_uid, (unsigned)allowed);
		BPrivate::KMessage reply(B_NOT_ALLOWED);
		kmsg.SendReply(&reply);
		return;
	}

	const char* user = NULL;
	const char* pass = NULL;
	if (kmsg.FindString("user", &user) != B_OK
			|| kmsg.FindString("password", &pass) != B_OK
			|| user == NULL || pass == NULL) {
		BPrivate::KMessage reply(B_BAD_VALUE);
		kmsg.SendReply(&reply);
		return;
	}

	sSessionLock.Lock();
	int greeterSlot = greeter_session();
	int greeterVt = greeterSlot >= 0 ? sSessions[greeterSlot].vt : 1;
	sSessionLock.Unlock();
	char tty[16];
	snprintf(tty, sizeof(tty), "tty%d", greeterVt);
	bool ok = verify_password(user, pass, tty);

	explicit_bzero(const_cast<char*>(pass), strlen(pass));

	if (!ok) {
		sAuthenticatedUser[0] = '\0';
		sAuthenticatedAt = 0;
		BPrivate::KMessage reply(B_PERMISSION_DENIED);
		kmsg.SendReply(&reply);
		return;
	}

	strncpy(sAuthenticatedUser, user, sizeof(sAuthenticatedUser) - 1);
	sAuthenticatedUser[sizeof(sAuthenticatedUser) - 1] = '\0';
	sAuthenticatedAt = system_time();

	BPrivate::KMessage reply(B_OK);
	reply.AddString("user", user);
	kmsg.SendReply(&reply);
}


static int32
launch_daemon_thread(void* /*data*/)
{
	while (sRunning) {
		port_message_info mi = {};
		status_t infoRc = get_port_message_info_etc(sLaunchPort, &mi,
			B_RELATIVE_TIMEOUT, 50000);

		if (infoRc == B_TIMED_OUT || infoRc == B_INTERRUPTED) {
			continue;
		}
		if (infoRc < B_OK)
			break;

		ssize_t bufSize = (ssize_t)mi.size;
		int32 code = 0;
		void* buf = (bufSize > 0) ? malloc(bufSize) : NULL;

		ssize_t r = read_port(sLaunchPort, &code, buf,
			bufSize > 0 ? bufSize : 0);
		if (r < B_OK) {
			free(buf);
			continue;
		}

		if (code == 'KMSG') {
			BPrivate::KMessage kmsg;
			if (bufSize > 0)
				kmsg.SetTo((const void*)buf, bufSize);
			if (kmsg.What() == BPrivate::B_LAUNCH_JOB) {
				if (!sShuttingDown)
					handle_launch_job(kmsg, mi.sender, mi.sender_team);
			} else if (kmsg.What() == BPrivate::B_JANUS_AUTH_REQUEST) {
				if (!sShuttingDown)
					handle_auth_request(kmsg, mi.sender);
			} else if (kmsg.What() == BPrivate::B_JANUS_LOGIN_OK) {
				if (!sShuttingDown)
					handle_login_ok(kmsg, mi.sender);
			} else if (kmsg.What() == BPrivate::B_JANUS_SWITCH_VT) {
				if (!sShuttingDown)
					handle_switch_vt(kmsg, mi.sender, mi.sender_team);
			} else if (kmsg.What() == BPrivate::B_JANUS_LOGOUT) {
				jdbg("MSG B_JANUS_LOGOUT received (shuttingDown=%d)",
					(int)sShuttingDown);
				if (!sShuttingDown)
					handle_logout(kmsg, mi.sender, mi.sender_team);
			} else if (kmsg.What() == BPrivate::B_JANUS_LOCK_SESSION) {
				if (!sShuttingDown)
					handle_lock_session(kmsg, mi.sender, mi.sender_team);
			} else if (kmsg.What() == BPrivate::B_JANUS_LIST_SESSIONS) {
				if (!sShuttingDown)
					handle_list_sessions(kmsg, mi.sender);
			} else if (kmsg.What()
					== BPrivate::B_JANUS_SWITCH_TO_SESSION) {
				if (!sShuttingDown)
					handle_switch_to_session(kmsg, mi.sender);
			} else if (kmsg.What() == BPrivate::B_JANUS_SWITCH_USER) {
				if (!sShuttingDown)
					handle_switch_user(kmsg, mi.sender, mi.sender_team);
			} else if (kmsg.What() == BPrivate::B_JANUS_UNLOCK_AUTH) {
				if (!sShuttingDown)
					handle_unlock_auth(kmsg, mi.sender, mi.sender_team);
			} else if (kmsg.What() == BPrivate::B_JANUS_LOCKER_DIED) {
				handle_locker_died(kmsg, mi.sender, mi.sender_team);
			} else if (kmsg.What() == BPrivate::B_JANUS_APP_SERVER_RESTARTED) {
				handle_app_server_restarted(kmsg, mi.sender,
					mi.sender_team);
			} else if (kmsg.What() == BPrivate::B_JANUS_SESSION_HELLO) {
				handle_session_hello(kmsg, mi.sender_team);
			} else if (kmsg.What() == BPrivate::B_JANUS_REGISTER_APP) {
				handle_register_app(kmsg, mi.sender, mi.sender_team);
			} else if (kmsg.What() == BPrivate::B_JANUS_UNREGISTER_APP) {
				handle_unregister_app(kmsg, mi.sender, mi.sender_team);
			}
		} else {
			BMessage* msg = new BMessage();
			BMemoryIO flat(buf, bufSize > 0 ? (size_t)bufSize : 0);
			if (bufSize > 0 && msg->Unflatten(&flat) == B_OK) {
				switch (msg->what) {
					case BPrivate::B_GET_LAUNCH_DATA:
						handle_get_launch_data(msg, mi.sender, mi.sender_team);
						break;
					case BPrivate::B_REG_SHUTDOWN_FINISHED: {
						if (!sender_may_control_session(mi.sender)) {
							fprintf(stderr, "janus: shutdown request rejected "
								"from uid=%u\n", (unsigned)mi.sender);
							break;
						}
						bool reboot = false;
						msg->FindBool("reboot", &reboot);
						jdbg("MSG B_REG_SHUTDOWN_FINISHED received reboot=%d",
							(int)reboot);
						delete msg;
						msg = NULL;
						free(buf);
						buf = NULL;
						janus_handle_shutdown(reboot);
						break;
					}
					default:
						if (msg->IsSourceWaiting()) {
							BMessage reply(B_NOT_SUPPORTED);
							msg->SendReply(&reply);
						}
						break;
				}
			}
			delete msg;
		}

		free(buf);
	}
	return 0;
}


static bool
init_launch_daemon_port()
{
	sLaunchPort = create_port(50, B_LAUNCH_DAEMON_PORT_NAME);
	if (sLaunchPort < 0) {
		fprintf(stderr, "janus: failed to create launch daemon port: %s\n",
			strerror(errno));
		return false;
	}
	_kern_port_set_visible(sLaunchPort, 1);

	thread_id t = spawn_thread(launch_daemon_thread, "janus:launch_daemon",
		B_NORMAL_PRIORITY, NULL);
	if (t < 0) {
		fprintf(stderr, "janus: failed to spawn launch daemon thread\n");
		delete_port(sLaunchPort);
		sLaunchPort = -1;
		return false;
	}

	resume_thread(t);
	printf("janus: launch daemon port created (port=%d)\n", (int)sLaunchPort);
	return true;
}


// Burst limit shared by the units janus supervises: five restarts in 30 s,
// the wait before each doubling up to 8 s.
static const RestartPolicy kSupervisedPolicy = { 5, 30 * 1000000LL,
	8 * 1000000LL };

struct RestartState {
	bigtime_t windowStart;
	int       attempts;
	bigtime_t due;
};

static RestartState sGreeterRestart;
static bool         sGreeterRestartActivate = false;


// Charges one restart against the policy; false once the budget is spent.
static bool
schedule_supervised_restart(RestartState& state, const char* what)
{
	bigtime_t now = system_time();
	if (restart_window_expired(now, state.windowStart,
			kSupervisedPolicy.windowUsec)) {
		state.windowStart = now;
		state.attempts = 0;
	}
	if (!restart_within_budget(state.attempts, &kSupervisedPolicy)) {
		fprintf(stderr, "janus: %s keeps dying; not restarting it again "
			"for now\n", what);
		return false;
	}
	state.attempts++;
	bigtime_t delay = restart_delay_usec(state.attempts,
		kSupervisedPolicy.maxDelayUsec);
	state.due = now + delay;
	fprintf(stderr, "janus: %s died; restart %d/%d in %" B_PRId64 " s\n", what,
		state.attempts, kSupervisedPolicy.budget, delay / 1000000);
	return true;
}


static void
sig_handler(int /*sig*/)
{
	sRunning = false;
}


static void
daemon_loop()
{
	uint64_t watchdogUsec = 0;
	if (sd_watchdog_enabled(0, &watchdogUsec) <= 0)
		watchdogUsec = 0;
	bigtime_t lastPing = 0;

	while (sRunning) {
		usleep(200 * 1000);

		if (watchdogUsec != 0
				&& system_time() - lastPing >= (bigtime_t)watchdogUsec / 2) {
			sd_notify(0, "WATCHDOG=1");
			lastPing = system_time();
		}

		if (!sShuttingDown && sGreeterRestart.due != 0
				&& system_time() >= sGreeterRestart.due) {
			sGreeterRestart.due = 0;
			int slot = reserve_session("vos_login", true);
			if (slot >= 0)
				spawn_session_op(SessionOp::kAdd, slot,
					sGreeterRestartActivate);
		}

		pid_t reaped;
		int status = 0;
		while (!sShuttingDown
				&& (reaped = waitpid(-1, &status, WNOHANG)) > 0) {
			invalidate_app_by_pid(reaped);

			sSessionLock.Lock();
			int slot = session_by_pid(reaped);
			bool removing = slot >= 0 && sSessions[slot].removing;
			bool greeter = slot >= 0 && sSessions[slot].greeter;
			bool current = slot == sCurrentSession;
			sSessionLock.Unlock();
			if (slot < 0 || removing)
				continue;

			if (!greeter) {
				// A user session that ended on its own (its window
				// server went away) returns to the greeter.
				fprintf(stderr, "janus: session pid=%d ended; "
					"returning to greeter\n", (int)reaped);
				spawn_session_op(SessionOp::kRemove, slot, false);
			} else {
				// The greeter is gone: free its slot, and restart it if
				// it crashed.
				sSessionLock.Lock();
				sSessions[slot].pid = -1;
				sSessionLock.Unlock();
				spawn_session_op(SessionOp::kRemove, slot, false);
				if (exit_warrants_restart(status)
						&& schedule_supervised_restart(sGreeterRestart,
							"greeter"))
					sGreeterRestartActivate = current;
			}
		}
	}
}


// Ends every session; the greeter and the users' alike.
static void
terminate_all_sessions()
{
	pid_t pids[JANUS_MAX_SESSIONS];
	sSessionLock.Lock();
	for (int i = 0; i < JANUS_MAX_SESSIONS; i++) {
		pids[i] = sSessions[i].used ? sSessions[i].pid : -1;
		sSessions[i].pid = -1;
		sSessions[i].removing = sSessions[i].used;
	}
	sSessionLock.Unlock();

	for (int i = 0; i < JANUS_MAX_SESSIONS; i++)
		terminate_and_wait_session(pids[i]);
}


static void
janus_handle_shutdown(bool reboot)
{
	jdbg("janus_handle_shutdown() ENTER reboot=%d", reboot);
	fprintf(stderr, "janus: shutdown handover received, reboot=%d\n", reboot);

	int shutdownMarkerFd = open("/run/vos/shutting-down",
		O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
	if (shutdownMarkerFd >= 0)
		close(shutdownMarkerFd);

	// Set BEFORE _kern_shutdown so the poll-loop reaper doesn't steal the
	// systemctl child's waitpid status.
	sShuttingDown = true;

	terminate_all_sessions();

	sync();

	status_t status = _kern_shutdown(reboot);
	if (status != B_OK) {
		fprintf(stderr, "janus: _kern_shutdown failed (0x%x); "
			"returning to main loop so systemd can retry\n", status);
		unlink("/run/vos/shutting-down");
		sShuttingDown = false;
		return;
	}
}


int
main(int argc, char** argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	setvbuf(stderr, NULL, _IONBF, 0);


	signal(SIGTERM, sig_handler);
	signal(SIGINT,  sig_handler);
	signal(SIGCHLD, SIG_DFL);

	runtime_dir();

	if (access("/var/lib/vos/greeter-enabled", F_OK) == 0)
		sGreeterMode = true;

	char initialUser[64] = "";
	bool initialGreeter = sGreeterMode;
	bool haveIdentity = resolve_initial_identity(initialUser,
		sizeof(initialUser), &initialGreeter);
	if (!haveIdentity) {
		fprintf(stderr, "janus: initial login identity not resolved "
			"(user-mode: getpwuid failed; system-mode: check "
			"VOS_DEFAULT_USER)\n");
	}
	sGreeterMode = initialGreeter;

	if (!init_launch_daemon_port())
		return 1;

	{
		pthread_t th;
		if (pthread_create(&th, NULL, logind_watch_thread, NULL) == 0)
			pthread_detach(th);
		else
			fprintf(stderr, "janus: logind_watch_thread: %s\n",
				strerror(errno));
	}

	{
		pthread_t th;
		if (pthread_create(&th, NULL, active_vt_watch_thread, NULL) == 0)
			pthread_detach(th);
		else
			fprintf(stderr, "janus: active_vt_watch_thread: %s\n",
				strerror(errno));
	}

	// Only the root janus can open these nodes.
	if (sSystemMode) {
		pthread_t th;
		if (pthread_create(&th, NULL, input_device_socket_thread, NULL) == 0)
			pthread_detach(th);
		else
			fprintf(stderr, "janus: input_device_socket_thread: %s\n",
				strerror(errno));
	}

	sd_notify(0, "READY=1");

	if (sSystemMode && haveIdentity) {
		// A janus restarted during a reboot must not flash the greeter.
		if (access("/run/vos/shutting-down", F_OK) == 0) {
			jdbg("startup: shutdown in progress — NOT spawning session chain");
			fprintf(stderr, "janus: shutdown in progress; not spawning session\n");
		} else {
			printf("janus: spawning initial janus_session for %s "
				"(greeter=%d)\n", initialUser, (int)initialGreeter);
			int slot = reserve_session(initialUser, initialGreeter);
			if (slot >= 0)
				spawn_session_op(SessionOp::kAdd, slot, false);
		}
	} else if (!sSystemMode && haveIdentity) {
		int slot = reserve_session(initialUser, false);
		if (slot >= 0)
			spawn_session_op(SessionOp::kAdd, slot, false);
	}

	daemon_loop();

	sRunning = false;

	terminate_all_sessions();

	if (sLaunchPort >= 0) {
		delete_port(sLaunchPort);
		sLaunchPort = -1;
	}
	return 0;
}
