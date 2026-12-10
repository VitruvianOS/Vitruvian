/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#include "WebMailStrings.h"
#include "MailView.h"
#include <private/web/WebProfile.h>
#include <private/web/WebNavigation.h>
#include <MailProviders.h>
#include "UnreadParser.h"
#include "WebMailMessages.h"

#include <Application.h>
#include <Message.h>
#include <Messenger.h>
#include <WebDefs.h>
#include <Window.h>

#include <stdio.h>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>


namespace {


// Watches the document title for a "(N)" group (every provider in the
// catalog uses one) and posts the count through the webmail handler.
const char* kBadgeScript =
	"(function(){"
	"function post(n){"
	"try{window.webkit.messageHandlers.webmail.postMessage("
	"JSON.stringify({type:'badge',count:n}));}catch(e){}"
	"}"
	"function scan(){"
	"var m=/\\((\\d+)\\)/.exec(document.title);"
	"post(m?parseInt(m[1],10):0);"
	"}"
	"setInterval(scan,5000);"
	"document.addEventListener('DOMContentLoaded',scan);"
	"scan();"
	"})();";



// Mail text must never reach the page as code.
BString
JsString(const char* text)
{
	BString out("\"");
	for (const unsigned char* c = (const unsigned char*)(text != NULL
			? text : ""); *c != '\0'; c++) {
		switch (*c) {
			case '"': out << "\\\""; break;
			case '\\': out << "\\\\"; break;
			case '\n': out << "\\n"; break;
			case '\r': out << "\\r"; break;
			case '\t': out << "\\t"; break;
			case '<': out << "\\u003c"; break;
			default:
				if (*c < 0x20) {
					char escaped[8];
					snprintf(escaped, sizeof(escaped), "\\u%04x", *c);
					out << escaped;
				} else if (c[0] == 0xe2 && c[1] == 0x80
					&& (c[2] == 0xa8 || c[2] == 0xa9)) {
					// U+2028/U+2029 end a line in older JavaScript.
					out << (c[2] == 0xa8 ? "\\u2028" : "\\u2029");
					c += 2;
				} else
					out << (char)*c;
				break;
		}
	}
	out << "\"";
	return out;
}


// Minimal readers for the flat message bodies, the top-level-only
// pattern of WebkitBridge.cpp's _GMReadString: a key inside a string
// value or a nested object must not shadow the real one.
static bool
JsonReadString(const std::string& body, size_t* pos, std::string* into)
{
	if (*pos >= body.size() || body[*pos] != '"')
		return false;
	(*pos)++;
	into->clear();
	while (*pos < body.size() && body[*pos] != '"') {
		char c = body[(*pos)++];
		if (c != '\\') {
			*into += c;
			continue;
		}
		if (*pos >= body.size())
			return false;
		char esc = body[(*pos)++];
		switch (esc) {
			case 'n': *into += '\n'; break;
			case 'r': *into += '\r'; break;
			case 't': *into += '\t'; break;
			case 'b': *into += '\b'; break;
			case 'f': *into += '\f'; break;
			case 'u': {
				if (body.size() - *pos < 4)
					return false;
				unsigned code = 0;
				for (int i = 0; i < 4; i++) {
					char hex = body[(*pos)++];
					code <<= 4;
					if (hex >= '0' && hex <= '9')
						code |= (unsigned)(hex - '0');
					else if (hex >= 'a' && hex <= 'f')
						code |= (unsigned)(hex - 'a' + 10);
					else if (hex >= 'A' && hex <= 'F')
						code |= (unsigned)(hex - 'A' + 10);
					else
						return false;
				}
				if (code < 0x80)
					*into += (char)code;
				else if (code < 0x800) {
					*into += (char)(0xC0 | (code >> 6));
					*into += (char)(0x80 | (code & 0x3F));
				} else if (code < 0x10000) {
					*into += (char)(0xE0 | (code >> 12));
					*into += (char)(0x80 | ((code >> 6) & 0x3F));
					*into += (char)(0x80 | (code & 0x3F));
				} else
					*into += '?';
				break;
			}
			default: *into += esc; break;
		}
	}
	if (*pos >= body.size())
		return false;
	(*pos)++;
	return true;
}


static bool
JsonSkipValue(const std::string& body, size_t* pos)
{
	while (*pos < body.size() && isspace((unsigned char)body[*pos]))
		(*pos)++;
	if (*pos >= body.size())
		return false;
	char c = body[*pos];
	if (c == '"') {
		std::string scratch;
		return JsonReadString(body, pos, &scratch);
	}
	if (c == '{' || c == '[') {
		char close = c == '{' ? '}' : ']';
		int depth = 0;
		while (*pos < body.size()) {
			char d = body[*pos];
			if (d == '"') {
				std::string scratch;
				if (!JsonReadString(body, pos, &scratch))
					return false;
				continue;
			}
			if (d == c)
				depth++;
			else if (d == close) {
				depth--;
				if (depth == 0) {
					(*pos)++;
					return true;
				}
			}
			(*pos)++;
		}
		return false;
	}
	while (*pos < body.size() && body[*pos] != ',' && body[*pos] != '}'
		&& body[*pos] != ']' && !isspace((unsigned char)body[*pos]))
		(*pos)++;
	return true;
}


// The top-level value for key: a string's contents or the raw token
// (number, true/false/null); "" when the key is absent.
static std::string
JsonField(const std::string& body, const char* key)
{
	size_t pos = 0;
	while (pos < body.size() && body[pos] != '{')
		pos++;
	if (pos >= body.size())
		return std::string();
	pos++;
	while (true) {
		while (pos < body.size() && (isspace((unsigned char)body[pos])
			|| body[pos] == ','))
			pos++;
		if (pos >= body.size() || body[pos] == '}')
			return std::string();
		std::string name;
		if (!JsonReadString(body, &pos, &name))
			return std::string();
		while (pos < body.size() && isspace((unsigned char)body[pos]))
			pos++;
		if (pos >= body.size() || body[pos] != ':')
			return std::string();
		pos++;
		while (pos < body.size() && isspace((unsigned char)body[pos]))
			pos++;
		if (name == key) {
			if (pos < body.size() && body[pos] == '"') {
				std::string value;
				if (JsonReadString(body, &pos, &value))
					return value;
				return std::string();
			}
			size_t end = pos;
			while (end < body.size() && body[end] != ','
				&& body[end] != '}' && body[end] != ']'
				&& !isspace((unsigned char)body[end]))
				end++;
			return body.substr(pos, end - pos);
		}
		if (!JsonSkipValue(body, &pos))
			return std::string();
	}
}


// Strict integer token: the badge count clamps to 0..99999 and
// anything non-numeric is ignored entirely.
static bool
JsonCount(const std::string& token, int32* out)
{
	if (token.empty())
		return false;
	size_t at = 0;
	bool negative = false;
	if (token[0] == '-') {
		negative = true;
		at = 1;
	}
	if (at >= token.size())
		return false;
	long long value = 0;
	for (; at < token.size(); at++) {
		if (token[at] < '0' || token[at] > '9')
			return false;
		if (value < 99999)
			value = value * 10 + (token[at] - '0');
	}
	if (negative)
		value = 0;
	if (value > 99999)
		value = 99999;
	*out = (int32)value;
	return true;
}


// The native view shows the bundled UI and nothing else: while the
// "webmail" handler is live no other page may load in it. Vetoed link
// clicks come back as B_WEB_PAGE_NEW_WINDOW and open in Net+.
static bool
NavigationAllowed(const char* url)
{
	if (url == NULL)
		return false;
	return strncmp(url, "vos-mail:", 9) == 0
		|| strcmp(url, "about:blank") == 0
		// Mail bodies render in the sandboxed iframe.
		|| strcmp(url, "about:srcdoc") == 0
		// Kit error page after a web process crash; no script.
		|| strncmp(url, "vos-error:", 10) == 0;
}


} // namespace


MailView::MailView(const Account& account)
	:
	BView("mail-view", B_WILL_DRAW | B_FULL_UPDATE_ON_RESIZE
		| B_FRAME_EVENTS),
	fAccount(account),
	fWebView(NULL),
	fSession(NULL),
	fUnread(0),
	fNative(account.kind != WEB_ACCOUNT)
{
	fWebView = new BWebView(Bounds(), "mail-webview");
	BPrivate::SetWebViewProfile(fWebView, BPrivate::B_WEB_PROFILE_MINIMAL);
	if (fNative) {
		// Web accounts show the provider's own webmail and need
		// their navigation; the native view stays on its page.
		BPrivate::SetWebViewNavigationFilter(fWebView,
			&NavigationAllowed);
	}
	fWebView->SetViewColor(ui_color(B_PANEL_BACKGROUND_COLOR));
	AddChild(fWebView);
}


MailView::~MailView()
{
	delete fSession;
}


void
MailView::AttachedToWindow()
{
	BView::AttachedToWindow();

	BMessenger windowMessenger(Window());
	fWebView->SetTarget(BMessenger(this, Window()));
	fWebView->AddScriptMessageHandler("webmail");

	if (fNative && fSession == NULL) {
		fSession = new MailSession(fAccount, windowMessenger);
		fSession->Start();
	}

	if (fNative) {
		// The native UI persists its state (current folder, scroll
		// position) in the account's web profile.
		AccountsService* accounts = DefaultAccountsService();
		fWebView->SetSession(
			accounts->WebProfilePath(fAccount.id.String()).String(),
			false);
		fWebView->SetJavaScriptEnabled(true);
	} else {
		AccountsService* accounts = DefaultAccountsService();
		fWebView->SetSession(
			accounts->WebProfilePath(fAccount.id.String()).String(),
			false);
		_InjectBadgeScript();
	}

	ResizeTo(Bounds().Width(), Bounds().Height());
}


void
MailView::MessageReceived(BMessage* message)
{
	// The web view targets this view so a post is never taken for
	// another account's page; everything else goes to the window.
	if (message->what == B_WEB_SCRIPT_MESSAGE)
		HandleScriptMessage(message);
	else
		Window()->PostMessage(message);
}


void
MailView::AllAttached()
{
	BView::AllAttached();

	// Load after the web view has created its bridge, or the URL is lost.
	if (fNative) {
		fWebView->MakeFocus(true);
		fWebView->LoadURL("vos-mail:/index.html");
		fSession->RequestFolders();
	} else {
		const WebProvider* provider = FindWebProvider(
			fAccount.provider.String());
		BString url = fAccount.url;
		if (url.Length() == 0 && provider != NULL)
			url = provider->url;
		if (url.Length() == 0)
			url = "about:blank";
		fWebView->LoadURL(url.String());
	}
}


void
MailView::FrameResized(float width, float height)
{
	BView::FrameResized(width, height);
	if (fWebView != NULL)
		fWebView->ResizeTo(width, height);
}


void
MailView::_InjectBadgeScript()
{
	// The provider may carry its own badge scraper; the generic title
	// scanner always runs.
	fWebView->AddUserScript(kBadgeScript, true);
	const WebProvider* provider = FindWebProvider(fAccount.provider.String());
	if (provider != NULL && provider->badgeScript != NULL)
		fWebView->AddUserScript(provider->badgeScript, false);
}


void
MailView::Compose(const BString& to, const BString& subject,
	const BString& body)
{
	if (!fNative) {
		const WebProvider* provider = FindWebProvider(
			fAccount.provider.String());
		BString url;
		if (ComposeURLFor(provider, to.String(), url))
			fWebView->LoadURL(url.String());
		return;
	}

	BString script;
	script << "vosMail.openCompose("
		<< JsString(to.String()) << ","
		<< JsString(subject.String()) << ","
		<< JsString(body.String()) << ");";
	fWebView->EvaluateJavaScript(script.String(), BMessenger(), 0);
}


void
MailView::CheckMail()
{
	if (fSession != NULL)
		fSession->Sync();
	else if (fWebView != NULL)
		fWebView->Reload();
}


void
MailView::SetUnread(int32 unread)
{
	fUnread = unread;
}


void
MailView::AttachPath(const char* path)
{
	if (fWebView == NULL || path == NULL)
		return;
	BString script;
	script << "vosMail.attach(" << JsString(path) << ");";
	fWebView->EvaluateJavaScript(script.String(), BMessenger(), 0);
}


void
MailView::HandleScriptMessage(BMessage* message)
{
	const char* body = NULL;
	if (message->FindString(B_WEB_BODY_FIELD, &body) != B_OK || body == NULL)
		return;

	std::string text(body);
	BString json(body);

	// Web accounts post the badge count; the native UI posts commands.
	// The actual "type" and "cmd" values pick the branch: subject or
	// body text must never decide which command runs.
	std::string type = JsonField(text, "type");
	if (type == "badge") {
		int32 unread = 0;
		if (!JsonCount(JsonField(text, "count"), &unread))
			return;
		SetUnread(unread);
		BMessage update(MSG_ACCOUNT_UNREAD);
		update.AddString(WEBMAIL_ACCOUNT_ID_FIELD, fAccount.id.String());
		update.AddInt32(WEBMAIL_UNREAD_FIELD, unread);
		Window()->PostMessage(&update);
		return;
	}

	if (fSession == NULL)
		return;

	std::string cmd = JsonField(text, "cmd");
	if (cmd == "folders") {
		fSession->RequestFolders();
	} else if (cmd == "headers") {
		fSession->RequestHeaders(fCurrentFolder.Length() > 0
			? fCurrentFolder : "INBOX", 1, 50);
	} else if (cmd == "message") {
		std::string uid = JsonField(text, "uid");
		if (!uid.empty())
			fSession->RequestMessage(fCurrentFolder, (uint32)atoi(uid.c_str()));
	} else if (cmd == "delete") {
		int32 uidAt = json.IFindFirst("\"uids\"");
		std::vector<uint32> uids;
		while (uidAt >= 0) {
			int32 bracket = json.FindFirst('[', uidAt);
			int32 end = json.FindFirst(']', uidAt);
			if (bracket < 0 || end < 0 || end <= bracket)
				break;
			BString list = StringMid(json, bracket + 1, end - bracket - 1);
			int32 at = 0;
			while (at < list.Length()) {
				int32 comma = list.FindFirst(',', at);
				BString number = comma != B_ERROR
					? StringMid(list, at, comma - at) : StringMid(list, at);
				uids.push_back((uint32)StringInteger(number));
				if (comma == B_ERROR)
					break;
				at = comma + 1;
			}
			break;
		}
		if (uids.size() > 0)
			fSession->DeleteMessages(fCurrentFolder, uids);
	} else if (cmd == "search") {
		fSession->Search(fCurrentFolder,
			JsonField(text, "criteria").c_str());
	} else if (cmd == "send" || cmd == "draft") {
		// The full compose object is JSON; the session builds MIME
		// from the MailCompose below. The compose payload carries its
		// own sub-fields, extracted with simple key scans (the UI and
		// the session share this tiny vocabulary).
		MailCompose compose;
		compose.fromAddress = fAccount.address;
		compose.fromName = fAccount.identityName;
		compose.signature = fAccount.signature;
		auto stringField = [&json](const char* key, BString& value) {
			int32 at = json.IFindFirst(key);
			if (at < 0)
				return;
			int32 quote = json.FindFirst('"', at + (int32)strlen(key));
			int32 close = quote != B_ERROR
				? json.FindFirst('"', quote + 1) : B_ERROR;
			if (quote >= 0 && close > quote)
				value = StringMid(json, quote + 1, close - quote - 1);
		};
		stringField("subject", compose.subject);
		stringField("body", compose.bodyText);
		// To/Cc/Bcc: pull every "address":"..." pair after the key.
		auto addressList = [&json](const char* key,
			std::vector<MailAddress>& list) {
			int32 at = json.IFindFirst(key);
			if (at < 0)
				return;
			int32 end = json.FindFirst(']', at);
			if (end < 0)
				return;
			BString section = StringMid(json, at, end - at);
			int32 scan = 0;
			while (true) {
				int32 field = section.IFindFirst("address", scan);
				if (field < 0)
					break;
				int32 quote = section.FindFirst('"', field);
				int32 colon = section.FindFirst(':', quote);
				int32 open = section.FindFirst('"', colon);
				int32 close = section.FindFirst('"', open + 1);
				if (open < 0 || close < 0)
					break;
				MailAddress entry;
				entry.address = StringMid(section, open + 1, close - open - 1);
				list.push_back(entry);
				scan = close;
			}
		};
		addressList("\"to\"", compose.to);
		addressList("\"cc\"", compose.cc);
		addressList("\"bcc\"", compose.bcc);
		if (cmd == "draft")
			fSession->SaveDraft(compose);
		else
			fSession->SendMessage(compose);
	} else if (cmd == "pickAttachment") {
		// Attachment picking: the file panel runs on the window
		// thread; the result comes back through MSG_COMPOSE_REQUESTED
		// and lands in the compose form via evaluate.
		BMessage pick(MSG_COMPOSE_REQUESTED);
		pick.AddString(WEBMAIL_ACCOUNT_ID_FIELD, fAccount.id.String());
		Window()->PostMessage(&pick);
	}
}


void
MailView::HandleNativeEvent(BMessage* message)
{
	int32 what = 0;
	message->FindInt32("webmail:what", &what);
	if (what == 0)
		return;

	// Translate session events into page calls. The page exposes
	// vosMail.dispatchEvent(type, payload).
	BString json;
	switch (what) {
		case kNativeEventFolders:
		{
			json = "{\"type\":\"folders\",\"folders\":[";
			int32 count = 0;
			message->FindInt32("webmail:count", &count);
			int32 nameIndex = 0;
			int32 displayIndex = 0;
			for (int32 i = 0; i < count; i++) {
				const char* name = NULL;
				const char* display = NULL;
				if (message->FindString("webmail:name", nameIndex++,
					&name) != B_OK) {
					name = "";
				}
				if (message->FindString("webmail:display", displayIndex++,
					&display) != B_OK) {
					display = name;
				}
				if (i > 0)
					json << ",";
				json << "{\"name\":" << JsString(name)
					<< ",\"display\":" << JsString(display) << "}";
			}
			json << "]}";
			break;
		}
		case kNativeEventHeaders:
		{
			const char* folder = NULL;
			message->FindString("webmail:folder", &folder);
			fCurrentFolder = folder != NULL ? folder : "INBOX";
			json = BString("{\"type\":\"headers\",\"folder\":")
				<< JsString(fCurrentFolder.String()) << ",\"messages\":[";
			int32 count = 0;
			message->FindInt32("webmail:count", &count);
			int32 uidIndex = 0;
			int32 subjectIndex = 0;
			int32 fromNameIndex = 0;
			int32 fromAddrIndex = 0;
			for (int32 i = 0; i < count; i++) {
				int32 uid = 0;
				message->FindInt32("webmail:uid", uidIndex++, &uid);
				const char* subject = "";
				message->FindString("webmail:subject", subjectIndex++,
					&subject);
				const char* fromName = "";
				message->FindString("webmail:from_name", fromNameIndex++,
					&fromName);
				const char* fromAddr = "";
				message->FindString("webmail:from_addr", fromAddrIndex++,
					&fromAddr);
				if (i > 0)
					json << ",";
				json << "{\"uid\":" << uid
					<< ",\"subject\":" << JsString(subject)
					<< ",\"fromName\":" << JsString(fromName)
					<< ",\"fromAddr\":" << JsString(fromAddr) << "}";
			}
			json << "]}";
			break;
		}
		case kNativeEventMessage:
		{
			int32 uid = 0;
			message->FindInt32("webmail:uid", &uid);
			const char* subject = "";
			message->FindString("webmail:subject", &subject);
			const char* text = "";
			message->FindString("webmail:text", &text);
			const char* html = "";
			message->FindString("webmail:html", &html);
			json = BString("{\"type\":\"message\",\"uid\":") << uid
				<< ",\"subject\":" << JsString(subject)
				<< ",\"text\":" << JsString(text)
				<< ",\"html\":" << JsString(html) << "}";
			break;
		}
		case kNativeEventNewMail:
			json = "{\"type\":\"newMail\"}";
			break;
		case kNativeEventSent:
			json = "{\"type\":\"sent\"}";
			break;
		case kNativeEventError:
		{
			const char* error = "";
			message->FindString(WEBMAIL_ERROR_FIELD, &error);
			json = BString("{\"type\":\"error\",\"message\":")
				<< JsString(error) << "}";
			break;
		}
		default:
			return;
	}
	_DispatchToPage(json);
}


void
MailView::_DispatchToPage(const BString& json)
{
	if (fWebView == NULL)
		return;
	BString script;
	script << "vosMail.dispatchEvent(" << json << ");";
	fWebView->EvaluateJavaScript(script.String(), BMessenger(), 0);
}
