/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 */

#include "JunoClient.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <Messenger.h>
#include <Message.h>
#include <OS.h>
#include <String.h>

#include <Json.h>


static const char* kDaemonSearchPaths[] = {
	"/system/bin/junocoded",
	"/usr/local/bin/junocoded",
	"/usr/bin/junocoded",
	NULL
};


JunoClient::JunoClient(const BMessenger& target)
	:
	fTarget(target),
	fControlFd(-1),
	fEventsFd(-1),
	fAskFd(-1),
	fEventsThread(-1),
	fAskThread(-1),
	fNextId(0)
{
}


JunoClient::~JunoClient()
{
}


void
JunoClient::Quit()
{
	// V\OS: shutdown() does not wake a blocked recv(), so joining the
	// reader threads here would wedge the process forever.  Abandon
	// them instead; the app exits immediately after and takes the
	// threads with it.
	int eventsFd = fEventsFd;
	fEventsFd = -1;
	if (eventsFd >= 0)
		shutdown(eventsFd, SHUT_RDWR);
	int askFd = fAskFd;
	fAskFd = -1;
	if (askFd >= 0)
		shutdown(askFd, SHUT_RDWR);
	_ResetControl();
	// Ask the looper to quit itself instead of a cross-thread
	// BLooper::Quit(), which waits on the looper thread and can
	// wedge forever on V\OS port waits.
	PostMessage(_QUIT_);
}


// static
BString
JunoClient::_SocketPath()
{
	BString dir;
	const char* runtime = getenv("XDG_RUNTIME_DIR");
	if (runtime != NULL && runtime[0] != '\0')
		dir << runtime << "/junocode";
	else
		dir << "/tmp/junocode-" << (int32)getuid();
	dir << "/sock";
	return dir;
}


// static
void
JunoClient::_JsonString(BString& out, const char* value)
{
	out << '"';
	for (const unsigned char* c = (const unsigned char*)value;
			*c != '\0'; c++) {
		switch (*c) {
			case '"':
				out << "\\\"";
				break;
			case '\\':
				out << "\\\\";
				break;
			case '\n':
				out << "\\n";
				break;
			case '\r':
				out << "\\r";
				break;
			case '\t':
				out << "\\t";
				break;
			default:
				if (*c < 0x20)
					out << "\\u00" << BString().SetToFormat("%02X", *c).String();
				else
					out << (char)*c;
				break;
		}
	}
	out << '"';
}


status_t
JunoClient::_WriteFrame(int fd, const BString& body)
{
	uint32 length = body.Length();
	const char* bytes = body.String();
	ssize_t written = write(fd, &length, sizeof(length));
	if (written != (ssize_t)sizeof(length))
		return B_ERROR;
	size_t offset = 0;
	while (offset < length) {
		written = write(fd, bytes + offset, length - offset);
		if (written <= 0)
			return B_ERROR;
		offset += written;
	}
	return B_OK;
}


status_t
JunoClient::_ReadFrame(int fd, BString& body, uint32 limit)
{
	uint32 length = 0;
	char* bytes = (char*)&length;
	ssize_t got = 0;
	size_t offset = 0;
	while (offset < sizeof(length)) {
		got = read(fd, bytes + offset, sizeof(length) - offset);
		if (got <= 0)
			return B_ERROR;
		offset += got;
	}
	if (length < 2 || length > limit)
		return B_BAD_DATA;
	BString buffer;
	char chunk[4096];
	offset = 0;
	while (offset < length) {
		uint32 want = length - offset;
		if (want > sizeof(chunk))
			want = sizeof(chunk);
		got = read(fd, chunk, want);
		if (got <= 0)
			return B_ERROR;
		buffer.Append(chunk, got);
		offset += got;
	}
	body = buffer;
	return B_OK;
}


int
JunoClient::_Dial()
{
	BString path = _SocketPath();
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0)
		return -1;

	struct sockaddr_un address;
	memset(&address, 0, sizeof(address));
	address.sun_family = AF_UNIX;
	snprintf(address.sun_path, sizeof(address.sun_path), "%s",
		path.String());
	if (connect(fd, (struct sockaddr*)&address, sizeof(address)) == 0)
		return fd;

	int savedErrno = errno;
	close(fd);
	errno = savedErrno;
	return -1;
}


void
JunoClient::_SpawnDaemon()
{
	BString binary;
	const char* fromEnv = getenv("JUNOCODE_BIN");
	if (fromEnv != NULL && fromEnv[0] != '\0')
		binary = fromEnv;

	if (binary.IsEmpty()) {
		const char* path = getenv("PATH");
		if (path != NULL) {
			BString paths(path);
			int32 start = 0;
			BString entry;
			while (paths.FindFirst(':', start) >= 0 || start < paths.Length()) {
				int32 colon = paths.FindFirst(':', start);
				if (colon < 0)
					colon = paths.Length();
				entry = paths.String() + start;
				entry.Truncate(colon - start);
				if (!entry.IsEmpty()) {
					BString candidate;
					candidate << entry << "/junocoded";
					if (access(candidate.String(), X_OK) == 0) {
						binary = candidate;
						break;
					}
				}
				start = colon + 1;
				if (start > paths.Length())
					break;
			}
		}
	}

	if (binary.IsEmpty()) {
		for (int32 i = 0; kDaemonSearchPaths[i] != NULL; i++) {
			if (access(kDaemonSearchPaths[i], X_OK) == 0) {
				binary = kDaemonSearchPaths[i];
				break;
			}
		}
	}
	if (binary.IsEmpty())
		return;

	// the daemon wants its runtime directory private before it binds
	BString socketPath = _SocketPath();
	BString dir(socketPath);
	const char* slash = strrchr(dir.String(), '/');
	if (slash != NULL && slash > dir.String()) {
		dir.Truncate(slash - dir.String());
		mkdir(dir.String(), 0700);
	}

	// double fork: the daemon must outlive us and not leave a zombie
	pid_t pid = fork();
	if (pid == 0) {
		setsid();
		if (fork() == 0) {
			int devNull = open("/dev/null", O_RDWR);
			if (devNull >= 0) {
				dup2(devNull, 0);
				dup2(devNull, 1);
				dup2(devNull, 2);
				if (devNull > 2)
					close(devNull);
			}
			char* argv[] = {
				(char*)binary.String(), (char*)"-autostart", NULL
			};
			execv(binary.String(), argv);
			_exit(127);
		}
		_exit(0);
	}
	if (pid > 0) {
		int status;
		waitpid(pid, &status, 0);
	}
}


status_t
JunoClient::_SendHello(int fd)
{
	status_t status = _WriteFrame(fd,
		"{\"v\":1,\"caps\":[\"fd_passing\"]}");
	if (status != B_OK)
		return status;
	BString body;
	status = _ReadFrame(fd, body, 1 << 20);
	if (status != B_OK)
		return status;
	BMessage reply;
	if (BJson::Parse(body, reply) != B_OK)
		return B_ERROR;
	bool ok = false;
	reply.FindBool("ok", &ok);
	return ok ? B_OK : B_ERROR;
}


void
JunoClient::_ResetControl()
{
	if (fControlFd >= 0) {
		close(fControlFd);
		fControlFd = -1;
	}
}


int
JunoClient::_EnsureControl()
{
	if (fControlFd >= 0)
		return fControlFd;

	BString socketPath = _SocketPath();
	int fd = _Dial();
	if (fd < 0 && errno == ECONNREFUSED) {
		// stale socket, nobody listens: remove it and start a daemon
		unlink(socketPath.String());
		fd = _Dial();
	}
	if (fd < 0) {
		// nobody home: start junocoded and wait for it to come up
		_SpawnDaemon();
		for (int32 i = 0; i < 50; i++) {
			fd = _Dial();
			if (fd >= 0)
				break;
			snooze(100 * 1000);
		}
	}
	if (fd < 0)
		return -1;
	if (_SendHello(fd) != B_OK) {
		close(fd);
		return -1;
	}
	// a wedged daemon must not hang this looper forever
	struct timeval timeout;
	timeout.tv_sec = 15;
	timeout.tv_usec = 0;
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
	fControlFd = fd;
	return fControlFd;
}


status_t
JunoClient::_Call(const BString& request, BMessage& reply,
	BString* error)
{
	int fd = _EnsureControl();
	if (fd < 0) {
		if (error != NULL)
			*error = "cannot reach junocoded";
		return B_NO_INIT;
	}
	if (_WriteFrame(fd, request) != B_OK) {
		_ResetControl();
		if (error != NULL)
			*error = "connection lost";
		return B_ERROR;
	}
	BString body;
	if (_ReadFrame(fd, body, 1 << 20) != B_OK) {
		_ResetControl();
		if (error != NULL)
			*error = "connection lost";
		return B_ERROR;
	}
	if (BJson::Parse(body, reply) != B_OK) {
		if (error != NULL)
			*error = "bad frame from junocoded";
		return B_ERROR;
	}
	BMessage err;
	if (reply.FindMessage("err", &err) == B_OK) {
		if (error != NULL) {
			BString message;
			err.FindString("msg", &message);
			if (message.IsEmpty())
				err.FindString("code", &message);
			*error = message;
		}
		return B_ERROR;
	}
	return B_OK;
}


void
JunoClient::_OpenEvents(const char* sid)
{
	_CloseEvents();
	_EnsureControl();
	int fd = _Dial();
	if (fd < 0) {
		BMessage out(M_JUNO_ERROR);
		out.AddString("where", "events");
		out.AddString("error", "cannot subscribe to events");
		fTarget.SendMessage(&out);
		return;
	}
	if (_SendHello(fd) != B_OK) {
		close(fd);
		BMessage out(M_JUNO_ERROR);
		out.AddString("where", "events");
		out.AddString("error", "daemon handshake failed");
		fTarget.SendMessage(&out);
		return;
	}
	BString request;
	request << "{\"id\":" << (int64)++fNextId
		<< ",\"op\":\"events\",\"session\":";
	_JsonString(request, sid);
	request << "}";
	if (_WriteFrame(fd, request) != B_OK) {
		close(fd);
		BMessage out(M_JUNO_ERROR);
		out.AddString("where", "events");
		out.AddString("error", "subscription failed");
		fTarget.SendMessage(&out);
		return;
	}
	BString body;
	if (_ReadFrame(fd, body, 1 << 20) != B_OK) {
		close(fd);
		BMessage out(M_JUNO_ERROR);
		out.AddString("where", "events");
		out.AddString("error", "subscription refused");
		fTarget.SendMessage(&out);
		return;
	}
	BMessage reply;
	if (BJson::Parse(body, reply) != B_OK) {
		close(fd);
		BMessage out(M_JUNO_ERROR);
		out.AddString("where", "events");
		out.AddString("error", "bad subscription reply");
		fTarget.SendMessage(&out);
		return;
	}
	bool ok = false;
	reply.FindBool("ok", &ok);
	if (!ok) {
		close(fd);
		BMessage out(M_JUNO_ERROR);
		out.AddString("where", "events");
		out.AddString("error", "subscription refused");
		fTarget.SendMessage(&out);
		return;
	}

	fEventsFd = fd;
	fEventsThread = spawn_thread(
		[](void* data) -> int32 {
			JunoClient* client = (JunoClient*)data;
			client->_EventsLoop(client->fEventsFd);
			return 0;
		},
		"coder events", B_NORMAL_PRIORITY, this);
	if (fEventsThread < 0) {
		close(fEventsFd);
		fEventsFd = -1;
		return;
	}
	resume_thread(fEventsThread);
}


void
JunoClient::_EventsLoop(int fd)
{
	for (;;) {
		BString body;
		if (_ReadFrame(fd, body, 1 << 20) != B_OK)
			break;
		BMessage frame;
		if (BJson::Parse(body, frame) != B_OK)
			continue;
		BString event;
		if (frame.FindString("event", &event) != B_OK)
			continue;
		BMessage out(M_JUNO_EVENT);
		out.AddString("event", event);
		BMessage data;
		if (frame.FindMessage("data", &data) == B_OK)
			out.AddMessage("data", &data);
		double dropped = 0;
		if (frame.FindDouble("dropped", &dropped) == B_OK)
			out.AddInt32("dropped", (int32)dropped);
		fTarget.SendMessage(&out);
	}
}


void
JunoClient::_CloseEvents()
{
	int fd = fEventsFd;
	thread_id thread = fEventsThread;
	fEventsFd = -1;
	fEventsThread = -1;
	if (fd >= 0)
		shutdown(fd, SHUT_RDWR);
	if (thread >= 0) {
		int32 status;
		wait_for_thread(thread, &status);
	}
	if (fd >= 0)
		close(fd);
}


void
JunoClient::_CreateSession(const char* cwd)
{
	BString request;
	request << "{\"id\":" << (int64)++fNextId
		<< ",\"op\":\"session.create\",\"kind\":\"agent\",\"cwd\":";
	_JsonString(request, cwd);
	request << ",\"approve\":{\"run\":\"ask\",\"write\":\"ask\","
		"\"network\":\"ask\",\"spawn\":\"ask\"}}";

	BMessage reply;
	BString error;
	if (_Call(request, reply, &error) != B_OK) {
		BMessage out(M_JUNO_SESSION_CREATED);
		out.AddString("error", error);
		fTarget.SendMessage(&out);
		return;
	}
	BMessage info;
	if (reply.FindMessage("session", &info) != B_OK) {
		BMessage out(M_JUNO_SESSION_CREATED);
		out.AddString("error", "no session in reply");
		fTarget.SendMessage(&out);
		return;
	}
	BString sid;
	info.FindString("id", &sid);
	fSessionId = sid;
	_OpenEvents(sid.String());

	BMessage out(M_JUNO_SESSION_CREATED);
	out.AddString("session", sid);
	out.AddString("cwd", cwd);
	out.AddMessage("info", &info);
	fTarget.SendMessage(&out);
}


void
JunoClient::_SendPrompt(const char* text)
{
	if (fSessionId.IsEmpty()) {
		BMessage out(M_JUNO_PROMPT_STATUS);
		out.AddString("error", "no session");
		fTarget.SendMessage(&out);
		return;
	}
	BString request;
	request << "{\"id\":" << (int64)++fNextId
		<< ",\"op\":\"agent.send\",\"session\":";
	_JsonString(request, fSessionId.String());
	request << ",\"text\":";
	_JsonString(request, text);
	request << "}";

	BMessage reply;
	BString error;
	BMessage out(M_JUNO_PROMPT_STATUS);
	if (_Call(request, reply, &error) != B_OK)
		out.AddString("error", error);
	fTarget.SendMessage(&out);
}


void
JunoClient::_Ask(const char* text)
{
	if (fSessionId.IsEmpty()) {
		BMessage out(M_JUNO_ERROR);
		out.AddString("where", "ask");
		out.AddString("error", "no session");
		fTarget.SendMessage(&out);
		return;
	}
	_CloseAsk();
	_EnsureControl();
	int fd = _Dial();
	if (fd < 0) {
		BMessage out(M_JUNO_ERROR);
		out.AddString("where", "ask");
		out.AddString("error", "cannot reach junocoded");
		fTarget.SendMessage(&out);
		return;
	}
	if (_SendHello(fd) != B_OK) {
		close(fd);
		BMessage out(M_JUNO_ERROR);
		out.AddString("where", "ask");
		out.AddString("error", "daemon handshake failed");
		fTarget.SendMessage(&out);
		return;
	}
	BString request;
	request << "{\"id\":" << (int64)++fNextId << ",\"op\":\"ask\","
		"\"session\":";
	_JsonString(request, fSessionId.String());
	request << ",\"text\":";
	_JsonString(request, text);
	request << "}";
	if (_WriteFrame(fd, request) != B_OK) {
		close(fd);
		BMessage out(M_JUNO_ERROR);
		out.AddString("where", "ask");
		out.AddString("error", "ask failed");
		fTarget.SendMessage(&out);
		return;
	}
	BString body;
	if (_ReadFrame(fd, body, 1 << 20) != B_OK) {
		close(fd);
		BMessage out(M_JUNO_ERROR);
		out.AddString("where", "ask");
		out.AddString("error", "ask refused");
		fTarget.SendMessage(&out);
		return;
	}
	BMessage reply;
	bool ok = false;
	if (BJson::Parse(body, reply) == B_OK)
		reply.FindBool("ok", &ok);
	if (!ok) {
		close(fd);
		BMessage out(M_JUNO_ERROR);
		out.AddString("where", "ask");
		out.AddString("error", "ask refused");
		fTarget.SendMessage(&out);
		return;
	}

	fAskFd = fd;
	fAskThread = spawn_thread(
		[](void* data) -> int32 {
			JunoClient* client = (JunoClient*)data;
			client->_AskLoop(client->fAskFd);
			return 0;
		},
		"coder ask", B_NORMAL_PRIORITY, this);
	if (fAskThread < 0) {
		close(fAskFd);
		fAskFd = -1;
		return;
	}
	resume_thread(fAskThread);
}


void
JunoClient::_AskLoop(int fd)
{
	for (;;) {
		BString body;
		if (_ReadFrame(fd, body, 1 << 20) != B_OK)
			break;
		BMessage frame;
		if (BJson::Parse(body, frame) != B_OK)
			continue;
		BMessage out(M_JUNO_ASK_EVENT);
		BString event;
		if (frame.FindString("event", &event) == B_OK)
			out.AddString("event", event);
		BString text;
		if (frame.FindString("text", &text) == B_OK)
			out.AddString("text", text);
		BString command;
		if (frame.FindString("command", &command) == B_OK)
			out.AddString("command", command);
		BMessage err;
		if (frame.FindMessage("err", &err) == B_OK) {
			BString message;
			err.FindString("msg", &message);
			out.AddString("error", message);
		}
		fTarget.SendMessage(&out);
		if (event == "ask.done" || out.HasString("error"))
			break;
	}
}


void
JunoClient::_CloseAsk()
{
	int fd = fAskFd;
	thread_id thread = fAskThread;
	fAskFd = -1;
	fAskThread = -1;
	if (fd >= 0)
		shutdown(fd, SHUT_RDWR);
	if (thread >= 0) {
		int32 status;
		wait_for_thread(thread, &status);
	}
	if (fd >= 0)
		close(fd);
}


void
JunoClient::_Stop()
{
	// an ask stream is cancelled by closing its connection
	if (fAskFd >= 0) {
		_CloseAsk();
		BMessage out(M_JUNO_ASK_EVENT);
		out.AddString("event", "ask.cancelled");
		fTarget.SendMessage(&out);
		return;
	}
	// a running turn is cancelled with agent.cancel
	if (fSessionId.IsEmpty())
		return;
	BString request;
	request << "{\"id\":" << (int64)++fNextId
		<< ",\"op\":\"agent.cancel\",\"session\":";
	_JsonString(request, fSessionId.String());
	request << "}";
	BMessage reply;
	_Call(request, reply, NULL);
}


void
JunoClient::_Approve(const char* approval, const char* decision)
{
	if (fSessionId.IsEmpty())
		return;
	BString request;
	request << "{\"id\":" << (int64)++fNextId
		<< ",\"op\":\"agent.approve\",\"session\":";
	_JsonString(request, fSessionId.String());
	request << ",\"approval\":";
	_JsonString(request, approval);
	request << ",\"decision\":";
	_JsonString(request, decision);
	request << "}";
	BMessage reply;
	BString error;
	if (_Call(request, reply, &error) != B_OK) {
		BMessage out(M_JUNO_ERROR);
		out.AddString("where", "approve");
		out.AddString("error", error);
		fTarget.SendMessage(&out);
	}
}


void
JunoClient::_ListSessions()
{
	BString request;
	request << "{\"id\":" << (int64)++fNextId
		<< ",\"op\":\"session.list\"}";
	BMessage reply;
	BString error;
	BMessage out(M_JUNO_SESSIONS);
	if (_Call(request, reply, &error) != B_OK) {
		out.AddString("error", error);
		fTarget.SendMessage(&out);
		return;
	}
	BMessage list;
	if (reply.FindMessage("sessions", &list) != B_OK) {
		fTarget.SendMessage(&out);
		return;
	}
	for (int32 i = 0; ; i++) {
		BMessage info;
		char name[16];
		snprintf(name, sizeof(name), "%ld", (long)i);
		if (list.FindMessage(name, &info) != B_OK)
			break;
		BString value;
		info.FindString("id", &value);
		out.AddString("ids", value);
		value = "";
		info.FindString("kind", &value);
		out.AddString("kinds", value);
		value = "";
		info.FindString("state", &value);
		out.AddString("states", value);
		value = "";
		info.FindString("cwd", &value);
		out.AddString("cwds", value);
		value = "";
		info.FindString("model", &value);
		out.AddString("models", value);
		bool busy = false;
		info.FindBool("busy", &busy);
		out.AddBool("busies", busy);
	}
	fTarget.SendMessage(&out);
}


void
JunoClient::_Attach(const char* sid)
{
	fSessionId = sid;
	_OpenEvents(sid);
	BMessage out(M_JUNO_ATTACHED);
	out.AddString("session", sid);
	fTarget.SendMessage(&out);
}


void
JunoClient::_Detach(const char* sid)
{
	_CloseEvents();
	if (sid != NULL && sid[0] != '\0') {
		// release the server-side attachment; agent sessions have no
		// terminal, so this only matters for shell sessions
		BString request;
		request << "{\"id\":" << (int64)++fNextId
			<< ",\"op\":\"session.detach\",\"session\":";
		_JsonString(request, sid);
		request << "}";
		BMessage reply;
		_Call(request, reply, NULL);
	}
	fSessionId = "";
	BMessage out(M_JUNO_DETACHED);
	if (sid != NULL)
		out.AddString("session", sid);
	fTarget.SendMessage(&out);
}


void
JunoClient::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case M_JUNO_CREATE_SESSION:
		{
			BString cwd;
			message->FindString("cwd", &cwd);
			_CreateSession(cwd.String());
			break;
		}
		case M_JUNO_SEND_PROMPT:
		{
			BString text;
			message->FindString("text", &text);
			_SendPrompt(text.String());
			break;
		}
		case M_JUNO_ASK:
		{
			BString text;
			message->FindString("text", &text);
			_Ask(text.String());
			break;
		}
		case M_JUNO_STOP:
			_Stop();
			break;
		case M_JUNO_APPROVE:
		{
			BString approval;
			BString decision;
			message->FindString("approval", &approval);
			message->FindString("decision", &decision);
			_Approve(approval.String(), decision.String());
			break;
		}
		case M_JUNO_LIST_SESSIONS:
			_ListSessions();
			break;
		case M_JUNO_ATTACH:
		{
			BString sid;
			message->FindString("session", &sid);
			_Attach(sid.String());
			break;
		}
		case M_JUNO_DETACH:
		{
			BString sid;
			message->FindString("session", &sid);
			_Detach(sid.String());
			break;
		}
		default:
			BLooper::MessageReceived(message);
			break;
	}
}
