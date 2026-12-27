/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the GPL License.
 */

#include <Catalog.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <Application.h>
#include <Box.h>
#include <Button.h>
#include <GroupLayout.h>
#include <LayoutBuilder.h>
#include <Screen.h>
#include <String.h>
#include <StringView.h>
#include <TextControl.h>
#include <View.h>
#include <Window.h>

#include <WindowPrivate.h>
#include <kernel/util/KMessage.h>
#include <LaunchDaemonDefs.h>


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "LoginWindow"


static const char* kAppSignature = "application/x-vnd.vos-login";
static const uint32 kMsgLogin  = 'lgin';
static const uint32 kMsgCancel = 'cncl';
static const uint32 kMsgReset  = 'rset';
static const uint32 kMsgRefreshSessions = 'rfss';
static const uint32 kMsgSwitchSession = 'swss';

static const float kFormHeight = 220;


static bool
is_unlock_mode(int argc, char** argv)
{
	if (getenv("VOS_UNLOCK") != NULL)
		return true;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--unlock") == 0)
			return true;
	}
	return false;
}


class LoginWindow : public BWindow {
public:
	LoginWindow(bool unlockMode);

	virtual void MessageReceived(BMessage* msg);

private:
	status_t _SendAuthRequest(const char* user, const char* password);
	status_t _SendUnlockAuth(const char* user, const char* password);
	status_t _SendLoginOk(const char* user, BString* error);
	void     _Reset();
	void     _ShowError(const char* text);
	void     _RefreshSessions();
	void     _SwitchToSession(const char* user);

	bool         fUnlockMode;
	BTextControl* fUser;
	BTextControl* fPassword;
	BStringView*  fStatus;
	BButton*      fLoginButton;
	BView*        fTop;
	BView*        fSessions;
};


LoginWindow::LoginWindow(bool unlockMode)
	:
	BWindow(BRect(0, 0, 420, unlockMode ? 200 : kFormHeight),
		unlockMode ? "V\\OS" : "Vitruvian",
		B_NO_BORDER_WINDOW_LOOK,
		kPasswordWindowFeel,
		B_NOT_MOVABLE | B_NOT_CLOSABLE | B_NOT_ZOOMABLE | B_NOT_MINIMIZABLE
		| B_NOT_RESIZABLE | B_ASYNCHRONOUS_CONTROLS, B_ALL_WORKSPACES),
	fUnlockMode(unlockMode),
	fSessions(NULL)
{
	BView* top = new BView(Bounds(), "top", B_FOLLOW_ALL, B_WILL_DRAW);
	top->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
	top->SetHighUIColor(B_PANEL_TEXT_COLOR);
	AddChild(top);
	fTop = top;

	BRect boxFrame(Bounds());
	boxFrame.InsetBy(10, 10);
	BBox* box = new BBox(boxFrame, "box", B_FOLLOW_NONE);
	box->SetLabel(unlockMode ? B_TRANSLATE("Screen locked") : B_TRANSLATE("Log in"));
	top->AddChild(box);

	// Pre-fill with our own login name unless we are vos_login.
	const char* defaultUser = "";
	struct passwd* self = getpwuid(getuid());
	if (self != NULL && self->pw_name != NULL
			&& strcmp(self->pw_name, "vos_login") != 0) {
		defaultUser = self->pw_name;
	}

	BRect r(20, 30, 380, 55);
	if (unlockMode) {
		// Unlock is only for the session user; the name is not editable.
		fUser = NULL;
		fPassword = new BTextControl(r, "password", B_TRANSLATE("Password:"), "", NULL,
			B_FOLLOW_NONE);
		fPassword->TextView()->HideTyping(true);
		fPassword->SetDivider(be_plain_font->StringWidth(B_TRANSLATE("Password:")) + 12);
		box->AddChild(fPassword);
		r.OffsetBy(0, 32);
	} else {
		fUser = new BTextControl(r, "user", B_TRANSLATE("Username:"), defaultUser, NULL,
			B_FOLLOW_NONE);
		fUser->SetDivider(be_plain_font->StringWidth(B_TRANSLATE("Password:")) + 12);
		box->AddChild(fUser);

		r.OffsetBy(0, 32);
		fPassword = new BTextControl(r, "password", B_TRANSLATE("Password:"), "", NULL,
			B_FOLLOW_NONE);
		fPassword->TextView()->HideTyping(true);
		fPassword->SetDivider(be_plain_font->StringWidth(B_TRANSLATE("Password:")) + 12);
		box->AddChild(fPassword);
		r.OffsetBy(0, 32);
	}

	fStatus = new BStringView(r, "status", "");
	fStatus->SetHighUIColor(B_FAILURE_COLOR);
	box->AddChild(fStatus);

	fLoginButton = new BButton(BRect(300, 130, 380, 155), "login",
		unlockMode ? B_TRANSLATE("Unlock") : B_TRANSLATE("Log in"),
		new BMessage(kMsgLogin),
		B_FOLLOW_NONE);
	fLoginButton->MakeDefault(true);
	box->AddChild(fLoginButton);

	if (*defaultUser != '\0' || unlockMode)
		fPassword->MakeFocus(true);
	else if (fUser != NULL)
		fUser->MakeFocus(true);

	BScreen screen(B_MAIN_SCREEN_ID);
	BRect scr = screen.Frame();
	MoveTo(scr.left + (scr.Width()  - Bounds().Width())  / 2,
	       scr.top  + (scr.Height() - Bounds().Height()) / 2);
}


void
LoginWindow::MessageReceived(BMessage* msg)
{
	switch (msg->what) {
		case kMsgLogin: {
			const char* user = fUnlockMode ? NULL : (fUser != NULL
				? fUser->Text() : NULL);
			const char* pass = fPassword->Text();
			if (!fUnlockMode && (user == NULL || *user == '\0')) {
				_ShowError(B_TRANSLATE("Enter a user name."));
				break;
			}
			// Enter in the user field moves on to the password.
			if (!fUnlockMode && fUser->TextView()->IsFocus()
				&& *pass == '\0') {
				fPassword->MakeFocus(true);
				break;
			}
			fLoginButton->SetEnabled(false);
			fStatus->SetText(B_TRANSLATE("Authenticating" B_UTF8_ELLIPSIS));

			if (fUnlockMode) {
				struct passwd* self = getpwuid(getuid());
				user = (self != NULL && self->pw_name != NULL)
					? self->pw_name : NULL;
				if (user == NULL) {
					_ShowError(B_TRANSLATE("No session user."));
					fLoginButton->SetEnabled(true);
					break;
				}
				status_t s = _SendUnlockAuth(user, pass);
				fPassword->SetText("");
				if (s != B_OK) {
					_ShowError(B_TRANSLATE("Authentication failed."));
					fLoginButton->SetEnabled(true);
					break;
				}
				// janus unlocked app_server on success.
				be_app->PostMessage(B_QUIT_REQUESTED);
				break;
			}

			status_t s = _SendAuthRequest(user, pass);
			fPassword->SetText("");
			if (s != B_OK) {
				_ShowError(B_TRANSLATE("Authentication failed."));
				fLoginButton->SetEnabled(true);
				break;
			}
			BString error;
			if (_SendLoginOk(user, &error) != B_OK) {
				_ShowError(error.Length() > 0 ? error.String()
					: B_TRANSLATE("Login failed."));
				fLoginButton->SetEnabled(true);
				break;
			}
			// The greeter keeps running behind the user's session.
			_Reset();
			break;
		}
		case kMsgReset:
			if (!fUnlockMode) {
				_Reset();
				_RefreshSessions();
			}
			break;
		case kMsgRefreshSessions:
			if (!fUnlockMode)
				_RefreshSessions();
			break;
		case kMsgSwitchSession: {
			const char* user = NULL;
			if (msg->FindString("user", &user) == B_OK)
				_SwitchToSession(user);
			break;
		}
		case kMsgCancel:
			if (fUnlockMode) {
				// No escape from the lock screen.
				_ShowError(B_TRANSLATE("Screen is locked."));
				break;
			}
			be_app->PostMessage(B_QUIT_REQUESTED);
			break;
		default:
			BWindow::MessageReceived(msg);
	}
}


void
LoginWindow::_Reset()
{
	fPassword->SetText("");
	if (fUser != NULL)
		fUser->SetText("");
	fStatus->SetText("");
	fLoginButton->SetEnabled(true);
	if (fUser != NULL)
		fUser->MakeFocus(true);
}


// Lists the running user sessions under the form; hidden when none run.
void
LoginWindow::_RefreshSessions()
{
	if (fSessions != NULL) {
		fTop->RemoveChild(fSessions);
		delete fSessions;
		fSessions = NULL;
	}

	BString users[8];
	int32 count = 0;
	port_id janus = find_port(B_LAUNCH_DAEMON_PORT_NAME);
	if (janus >= 0) {
		BPrivate::KMessage req(BPrivate::B_JANUS_LIST_SESSIONS);
		BPrivate::KMessage reply;
		if (req.SendTo(janus, -1, &reply) == B_OK && reply.What() == B_OK) {
			const char* name;
			while (count < 8 && reply.FindString("user", count, &name)
					== B_OK)
				users[count++] = name;
		}
	}

	float height = kFormHeight;
	if (count > 0) {
		fSessions = new BView("sessions", B_WILL_DRAW);
		fSessions->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
		BGroupLayout* group = new BGroupLayout(B_VERTICAL, 4);
		fSessions->SetLayout(group);
		BLayoutBuilder::Group<>(group)
			.SetInsets(10, 0, 10, 0)
			.Add(new BStringView("label", B_TRANSLATE("Running sessions:")));
		for (int32 i = 0; i < count; i++) {
			BMessage* msg = new BMessage(kMsgSwitchSession);
			msg->AddString("user", users[i].String());
			group->AddView(new BButton("session", users[i].String(), msg));
		}
		fTop->AddChild(fSessions);
		BSize size = fSessions->PreferredSize();
		fSessions->MoveTo(10, kFormHeight - 5);
		fSessions->ResizeTo(400, size.height);
		height = kFormHeight - 5 + size.height + 10;
	}

	if (Bounds().Height() != height) {
		ResizeTo(Bounds().Width(), height);
		BScreen screen(B_MAIN_SCREEN_ID);
		BRect scr = screen.Frame();
		MoveTo(scr.left + (scr.Width() - Bounds().Width()) / 2,
			scr.top + (scr.Height() - Bounds().Height()) / 2);
	}
}


void
LoginWindow::_SwitchToSession(const char* user)
{
	port_id janus = find_port(B_LAUNCH_DAEMON_PORT_NAME);
	if (janus < 0)
		return;

	BPrivate::KMessage req(BPrivate::B_JANUS_SWITCH_TO_SESSION);
	req.AddString("user", user);
	BPrivate::KMessage reply;
	if (req.SendTo(janus, -1, &reply) != B_OK || reply.What() != B_OK)
		_ShowError(B_TRANSLATE("Could not switch to that session."));
	else
		_ShowError("");
}


void
LoginWindow::_ShowError(const char* text)
{
	fStatus->SetText(text);
}


status_t
LoginWindow::_SendAuthRequest(const char* user, const char* password)
{
	port_id janus = find_port(B_LAUNCH_DAEMON_PORT_NAME);
	if (janus < 0)
		return janus;

	BPrivate::KMessage req(BPrivate::B_JANUS_AUTH_REQUEST);
	req.AddString("user", user);
	req.AddString("password", password);

	BPrivate::KMessage reply;
	status_t s = req.SendTo(janus, -1, &reply);
	if (s != B_OK)
		return s;
	return reply.What() == B_OK ? B_OK : B_PERMISSION_DENIED;
}


status_t
LoginWindow::_SendUnlockAuth(const char* user, const char* password)
{
	port_id janus = find_port(B_LAUNCH_DAEMON_PORT_NAME);
	if (janus < 0)
		return janus;

	BPrivate::KMessage req(BPrivate::B_JANUS_UNLOCK_AUTH);
	req.AddString("user", user);
	req.AddString("password", password);

	BPrivate::KMessage reply;
	status_t s = req.SendTo(janus, -1, &reply);
	if (s != B_OK)
		return s;
	return reply.What() == B_OK ? B_OK : B_PERMISSION_DENIED;
}


status_t
LoginWindow::_SendLoginOk(const char* user, BString* error)
{
	port_id janus = find_port(B_LAUNCH_DAEMON_PORT_NAME);
	if (janus < 0)
		return janus;

	BPrivate::KMessage msg(BPrivate::B_JANUS_LOGIN_OK);
	msg.AddString("user", user);
	BPrivate::KMessage reply;
	status_t s = msg.SendTo(janus, -1, &reply);
	if (s != B_OK)
		return s;
	if (reply.What() == B_OK)
		return B_OK;
	const char* text = NULL;
	if (reply.FindString("error", &text) == B_OK && text != NULL)
		error->SetTo(text);
	return B_ERROR;
}


class LoginApp : public BApplication {
public:
	LoginApp(bool unlockMode)
		:
		BApplication(kAppSignature),
		fUnlockMode(unlockMode)
	{
	}

	virtual void ReadyToRun() {
		fWindow = new LoginWindow(fUnlockMode);
		fWindow->Show();
		fWindow->PostMessage(kMsgRefreshSessions);
	}

	virtual void MessageReceived(BMessage* msg) {
		// Back on screen after another session was in front: start with
		// an empty form.
		if (msg->what == B_SEAT_ENABLED && fWindow != NULL)
			fWindow->PostMessage(kMsgReset);
		else
			BApplication::MessageReceived(msg);
	}

private:
	bool         fUnlockMode;
	LoginWindow* fWindow = NULL;
};


int
main(int argc, char** argv)
{
	LoginApp app(is_unlock_mode(argc, argv));
	app.Run();
	return 0;
}
