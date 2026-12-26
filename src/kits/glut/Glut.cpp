/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */


#include <GL/glut.h>

#include <atomic>
#include <map>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

#include <Application.h>
#include <Autolock.h>
#include <Cursor.h>
#include <GLView.h>
#include <Locker.h>
#include <MenuItem.h>
#include <OS.h>
#include <PopUpMenu.h>
#include <Screen.h>
#include <Window.h>


extern "C" {

void* glutStrokeRoman;
void* glutStrokeMonoRoman;
void* glutBitmap9By15;
void* glutBitmap8By13;
void* glutBitmapTimesRoman10;
void* glutBitmapTimesRoman24;
void* glutBitmapHelvetica10;
void* glutBitmapHelvetica12;
void* glutBitmapHelvetica18;


void
fgError(const char* fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	fprintf(stderr, "glut: ");
	vfprintf(stderr, fmt, args);
	fprintf(stderr, "\n");
	va_end(args);
	exit(1);
}


void
fgWarning(const char* fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	fprintf(stderr, "glut: ");
	vfprintf(stderr, fmt, args);
	fprintf(stderr, "\n");
	va_end(args);
}

}


namespace {


enum {
	kEventReshape = 1,
	kEventKeyboard,
	kEventKeyboardUp,
	kEventSpecial,
	kEventSpecialUp,
	kEventMouse,
	kEventMotion,
	kEventPassiveMotion,
	kEventEntry,
	kEventVisibility,
	kEventMenu,
	kEventMenuState,
	kEventClose
};

enum {
	kMsgSetTitle = 'gltT',
	kMsgMove = 'gltM',
	kMsgResize = 'gltR',
	kMsgFullScreen = 'gltF',
	kMsgShow = 'gltS',
	kMsgHide = 'gltH',
	kMsgIconify = 'gltI',
	kMsgPop = 'gltP',
	kMsgPush = 'gltU',
	kMsgCursor = 'gltC',
	kMsgMenuItem = 'gltm'
};

struct GlutEvent {
	int32	window;
	int32	a;
	int32	b;
	int32	c;
	int32	d;
	int32	modifiers;
};

struct MenuItemDef {
	std::string	label;
	int			value;
	bool		isSubMenu;
};

struct MenuDef {
	void		(*func)(int);
	std::vector<MenuItemDef> items;
};

struct Timer {
	bigtime_t	when;
	void		(*func)(int);
	int			value;
};

class GlutWindow;

struct WindowState {
	int			id;
	GlutWindow*	window;
	BGLView*	view;
	bool		needsRedisplay;
	int			menu[3];

	void		(*display)(void);
	void		(*reshape)(int, int);
	void		(*keyboard)(unsigned char, int, int);
	void		(*keyboardUp)(unsigned char, int, int);
	void		(*special)(int, int, int);
	void		(*specialUp)(int, int, int);
	void		(*mouse)(int, int, int, int);
	void		(*motion)(int, int);
	void		(*passiveMotion)(int, int);
	void		(*entry)(int);
	void		(*visibility)(int);
	void		(*windowStatus)(int);
};


port_id gPort = -1;
bigtime_t gStartTime = 0;
bool gInitialized = false;

unsigned int gDisplayMode = GLUT_RGB | GLUT_SINGLE;
int gInitX = -1;
int gInitY = -1;
int gInitWidth = 300;
int gInitHeight = 300;
bool gInitIconic = false;

std::map<int, WindowState*> gWindows;
int gNextWindow = 1;
WindowState* gCurrent = NULL;
WindowState* gLocked = NULL;

BLocker gMenuLock("glut menus");
std::map<int, MenuDef> gMenus;
int gNextMenu = 1;
int gCurrentMenu = 0;

std::vector<Timer> gTimers;
void (*gIdle)(void) = NULL;
void (*gMenuState)(int) = NULL;
void (*gMenuStatus)(int, int, int) = NULL;
int gModifiers = 0;


int
ToGlutModifiers(uint32 modifiers)
{
	int result = 0;
	if ((modifiers & B_SHIFT_KEY) != 0)
		result |= GLUT_ACTIVE_SHIFT;
	if ((modifiers & B_CONTROL_KEY) != 0)
		result |= GLUT_ACTIVE_CTRL;
	if ((modifiers & (B_COMMAND_KEY | B_OPTION_KEY)) != 0)
		result |= GLUT_ACTIVE_ALT;
	return result;
}


void
PostEvent(int32 code, const GlutEvent& event, bool mayDrop)
{
	if (gPort < 0)
		return;
	if (mayDrop)
		write_port_etc(gPort, code, &event, sizeof(event),
			B_RELATIVE_TIMEOUT, 0);
	else
		write_port(gPort, code, &event, sizeof(event));
}


BPopUpMenu*
BuildMenu(int id, int depth)
{
	std::map<int, MenuDef>::iterator it = gMenus.find(id);
	if (it == gMenus.end() || depth > 16)
		return NULL;

	BPopUpMenu* menu = new BPopUpMenu("glut", false, false);
	for (size_t i = 0; i < it->second.items.size(); i++) {
		const MenuItemDef& def = it->second.items[i];
		if (def.isSubMenu) {
			BPopUpMenu* sub = BuildMenu(def.value, depth + 1);
			if (sub == NULL)
				continue;
			sub->SetName(def.label.c_str());
			menu->AddItem(new BMenuItem(sub));
		} else {
			BMessage* message = new BMessage(kMsgMenuItem);
			message->AddInt32("menu", id);
			message->AddInt32("value", def.value);
			menu->AddItem(new BMenuItem(def.label.c_str(), message));
		}
	}
	return menu;
}


class GlutView : public BGLView {
public:
	GlutView(BRect frame, int id, uint32 options)
		:
		BGLView(frame, "glut", B_FOLLOW_ALL_SIDES, 0, options),
		fId(id),
		fButtons(0)
	{
		for (int i = 0; i < 3; i++)
			fMenu[i] = 0;
	}

	void AttachedToWindow()
	{
		BGLView::AttachedToWindow();
		SetEventMask(B_KEYBOARD_EVENTS);
		MakeFocus(true);
	}

	void FrameResized(float width, float height)
	{
		BGLView::FrameResized(width, height);
		_PostReshape();
	}

	void KeyDown(const char* bytes, int32 numBytes)
	{
		_Key(bytes, numBytes, false);
	}

	void KeyUp(const char* bytes, int32 numBytes)
	{
		_Key(bytes, numBytes, true);
	}

	void MouseDown(BPoint where)
	{
		BMessage* message = Window()->CurrentMessage();
		int32 buttons = 0;
		if (message != NULL)
			message->FindInt32("buttons", &buttons);

		int button = _ButtonIndex(buttons & ~fButtons);
		if (button >= 0) {
			int menu;
			{
				BAutolock _(gMenuLock);
				menu = fMenu[button];
			}
			if (menu != 0) {
				_RunMenu(menu, where);
				return;
			}
		}

		SetMouseEventMask(B_POINTER_EVENTS, B_NO_POINTER_HISTORY);
		_PostButtons(buttons, where);
	}

	void MouseUp(BPoint where)
	{
		_PostButtons(0, where);
	}

	void MouseMoved(BPoint where, uint32 transit, const BMessage* dragged)
	{
		GlutEvent event = {};
		event.window = fId;
		if (transit == B_ENTERED_VIEW || transit == B_EXITED_VIEW) {
			event.a = transit == B_ENTERED_VIEW ? GLUT_ENTERED : GLUT_LEFT;
			PostEvent(kEventEntry, event, false);
		}
		event.a = (int32)where.x;
		event.b = (int32)where.y;
		PostEvent(fButtons != 0 ? kEventMotion : kEventPassiveMotion, event,
			true);
	}

	void SetMenu(int button, int menu)
	{
		BAutolock _(gMenuLock);
		fMenu[button] = menu;
	}

private:
	void _PostReshape()
	{
		BRect bounds = Bounds();
		GlutEvent event = {};
		event.window = fId;
		event.a = bounds.IntegerWidth() + 1;
		event.b = bounds.IntegerHeight() + 1;
		PostEvent(kEventReshape, event, false);
	}

	int _ButtonIndex(int32 buttons)
	{
		if ((buttons & B_PRIMARY_MOUSE_BUTTON) != 0)
			return GLUT_LEFT_BUTTON;
		if ((buttons & B_TERTIARY_MOUSE_BUTTON) != 0)
			return GLUT_MIDDLE_BUTTON;
		if ((buttons & B_SECONDARY_MOUSE_BUTTON) != 0)
			return GLUT_RIGHT_BUTTON;
		return -1;
	}

	void _PostButtons(int32 buttons, BPoint where)
	{
		static const int32 kMasks[3] = { B_PRIMARY_MOUSE_BUTTON,
			B_TERTIARY_MOUSE_BUTTON, B_SECONDARY_MOUSE_BUTTON };

		GlutEvent event = {};
		event.window = fId;
		event.c = (int32)where.x;
		event.d = (int32)where.y;
		event.modifiers = ToGlutModifiers(modifiers());
		for (int i = 0; i < 3; i++) {
			bool was = (fButtons & kMasks[i]) != 0;
			bool is = (buttons & kMasks[i]) != 0;
			if (was == is)
				continue;
			event.a = i;
			event.b = is ? GLUT_DOWN : GLUT_UP;
			PostEvent(kEventMouse, event, false);
		}
		fButtons = buttons;
	}

	void _Key(const char* bytes, int32 numBytes, bool up)
	{
		GlutEvent event = {};
		event.window = fId;
		event.modifiers = ToGlutModifiers(modifiers());

		BPoint where;
		uint32 buttons;
		GetMouse(&where, &buttons, false);
		event.b = (int32)where.x;
		event.c = (int32)where.y;

		int special = 0;
		uint8 c = (uint8)bytes[0];
		switch (c) {
			case B_FUNCTION_KEY:
			{
				int32 key = 0;
				BMessage* message = Window()->CurrentMessage();
				if (message != NULL)
					message->FindInt32("key", &key);
				if (key >= B_F1_KEY && key <= B_F12_KEY)
					special = GLUT_KEY_F1 + key - B_F1_KEY;
				break;
			}
			case B_LEFT_ARROW:	special = GLUT_KEY_LEFT; break;
			case B_RIGHT_ARROW:	special = GLUT_KEY_RIGHT; break;
			case B_UP_ARROW:	special = GLUT_KEY_UP; break;
			case B_DOWN_ARROW:	special = GLUT_KEY_DOWN; break;
			case B_PAGE_UP:		special = GLUT_KEY_PAGE_UP; break;
			case B_PAGE_DOWN:	special = GLUT_KEY_PAGE_DOWN; break;
			case B_HOME:		special = GLUT_KEY_HOME; break;
			case B_END:			special = GLUT_KEY_END; break;
			case B_INSERT:		special = GLUT_KEY_INSERT; break;
		}

		if (special != 0) {
			event.a = special;
			PostEvent(up ? kEventSpecialUp : kEventSpecial, event, false);
			return;
		}

		if (numBytes != 1 || c >= 0x80)
			return;
		if (c == B_ENTER)
			c = '\r';
		event.a = c;
		PostEvent(up ? kEventKeyboardUp : kEventKeyboard, event, false);
	}

	void _RunMenu(int id, BPoint where)
	{
		GlutEvent event = {};
		event.window = fId;
		event.a = GLUT_MENU_IN_USE;
		event.b = (int32)where.x;
		event.c = (int32)where.y;
		PostEvent(kEventMenuState, event, false);

		BPopUpMenu* menu;
		{
			BAutolock _(gMenuLock);
			menu = BuildMenu(id, 0);
		}
		if (menu != NULL) {
			BMenuItem* item = menu->Go(ConvertToScreen(where), false, true);
			BMessage* message = item != NULL ? item->Message() : NULL;
			int32 menuId;
			int32 value;
			if (message != NULL && message->FindInt32("menu", &menuId) == B_OK
				&& message->FindInt32("value", &value) == B_OK) {
				GlutEvent selected = {};
				selected.window = fId;
				selected.a = menuId;
				selected.b = value;
				PostEvent(kEventMenu, selected, false);
			}
			delete menu;
		}

		event.a = GLUT_MENU_NOT_IN_USE;
		PostEvent(kEventMenuState, event, false);
	}

	int		fId;
	int32	fButtons;
	int		fMenu[3];
};


class GlutWindow : public BWindow {
public:
	GlutWindow(BRect frame, const char* title, int id, uint32 options)
		:
		BWindow(frame, title, B_TITLED_WINDOW, 0),
		fId(id),
		fDestroying(false),
		fFullScreen(false)
	{
		fView = new GlutView(Bounds(), id, options);
		AddChild(fView);
		_UpdateGeometry();
	}

	GlutView* View() const { return fView; }

	void Destroy()
	{
		fDestroying = true;
		PostMessage(B_QUIT_REQUESTED);
	}

	bool QuitRequested()
	{
		if (fDestroying)
			return true;
		GlutEvent event = {};
		event.window = fId;
		PostEvent(kEventClose, event, false);
		return false;
	}

	void FrameMoved(BPoint)
	{
		_UpdateGeometry();
	}

	void FrameResized(float, float)
	{
		_UpdateGeometry();
	}

	void Minimize(bool minimize)
	{
		BWindow::Minimize(minimize);
		_PostVisibility(!minimize);
	}

	void Hide()
	{
		BWindow::Hide();
		_PostVisibility(false);
	}

	void Show()
	{
		BWindow::Show();
		_PostVisibility(true);
	}

	void MessageReceived(BMessage* message)
	{
		int32 x;
		int32 y;
		switch (message->what) {
			case kMsgSetTitle:
			{
				const char* title;
				if (message->FindString("title", &title) == B_OK)
					SetTitle(title);
				break;
			}
			case kMsgMove:
				if (message->FindInt32("x", &x) == B_OK
					&& message->FindInt32("y", &y) == B_OK) {
					_LeaveFullScreen();
					MoveTo(x, y);
				}
				break;
			case kMsgResize:
				if (message->FindInt32("x", &x) == B_OK
					&& message->FindInt32("y", &y) == B_OK) {
					_LeaveFullScreen();
					ResizeTo(x - 1, y - 1);
				}
				break;
			case kMsgFullScreen:
				_EnterFullScreen();
				break;
			case kMsgShow:
				if (IsMinimized())
					Minimize(false);
				if (IsHidden())
					Show();
				break;
			case kMsgHide:
				if (!IsHidden())
					Hide();
				break;
			case kMsgIconify:
				Minimize(true);
				break;
			case kMsgPop:
				Activate(true);
				break;
			case kMsgPush:
				SendBehind(NULL);
				break;
			case kMsgCursor:
				if (message->FindInt32("cursor", &x) == B_OK) {
					BCursor cursor((BCursorID)x);
					fView->SetViewCursor(&cursor);
				}
				break;
			default:
				BWindow::MessageReceived(message);
		}
	}

	std::atomic<int32>	fX;
	std::atomic<int32>	fY;
	std::atomic<int32>	fWidth;
	std::atomic<int32>	fHeight;

private:
	void _UpdateGeometry()
	{
		BRect frame = Frame();
		fX = (int32)frame.left;
		fY = (int32)frame.top;
		fWidth = frame.IntegerWidth() + 1;
		fHeight = frame.IntegerHeight() + 1;
	}

	void _PostVisibility(bool visible)
	{
		GlutEvent event = {};
		event.window = fId;
		event.a = visible ? 1 : 0;
		PostEvent(kEventVisibility, event, false);
	}

	void _EnterFullScreen()
	{
		if (fFullScreen)
			return;
		fSavedFrame = Frame();
		fFullScreen = true;
		BScreen screen(this);
		BRect frame = screen.Frame();
		SetLook(B_NO_BORDER_WINDOW_LOOK);
		MoveTo(frame.LeftTop());
		ResizeTo(frame.Width(), frame.Height());
	}

	void _LeaveFullScreen()
	{
		if (!fFullScreen)
			return;
		fFullScreen = false;
		SetLook(B_TITLED_WINDOW_LOOK);
		MoveTo(fSavedFrame.LeftTop());
		ResizeTo(fSavedFrame.Width(), fSavedFrame.Height());
	}

	int			fId;
	GlutView*	fView;
	bool		fDestroying;
	bool		fFullScreen;
	BRect		fSavedFrame;
};


status_t
RunApplication(void*)
{
	be_app->Lock();
	be_app->Run();
	return B_OK;
}


void
EnsureRuntime()
{
	if (gStartTime == 0)
		gStartTime = system_time();
	if (gPort < 0)
		gPort = create_port(512, "glut events");
	if (be_app != NULL)
		return;

	new BApplication("application/x-vnd.vos-glut");
	be_app->Unlock();
	thread_id thread = spawn_thread(RunApplication, "glut application",
		B_NORMAL_PRIORITY, NULL);
	if (thread >= 0)
		resume_thread(thread);
}


void
ReleaseGL()
{
	if (gLocked != NULL) {
		gLocked->view->UnlockGL();
		gLocked = NULL;
	}
}


void
MakeCurrent(WindowState* state)
{
	if (gLocked == state)
		return;
	ReleaseGL();
	if (state != NULL) {
		state->view->LockGL();
		gLocked = state;
	}
}


WindowState*
FindWindow(int id)
{
	std::map<int, WindowState*>::iterator it = gWindows.find(id);
	return it != gWindows.end() ? it->second : NULL;
}


void
PostToWindow(WindowState* state, BMessage* message)
{
	if (state != NULL)
		state->window->PostMessage(message);
}


void
Dispatch(int32 code, const GlutEvent& event)
{
	if (code == kEventMenuState) {
		if (gMenuStatus != NULL)
			gMenuStatus(event.a, event.b, event.c);
		else if (gMenuState != NULL)
			gMenuState(event.a);
		return;
	}

	WindowState* state = FindWindow(event.window);
	if (state == NULL)
		return;

	gCurrent = state;
	MakeCurrent(state);
	gModifiers = event.modifiers;

	switch (code) {
		case kEventReshape:
			if (state->reshape != NULL)
				state->reshape(event.a, event.b);
			else
				glViewport(0, 0, event.a, event.b);
			state->needsRedisplay = true;
			break;
		case kEventKeyboard:
			if (state->keyboard != NULL)
				state->keyboard(event.a, event.b, event.c);
			break;
		case kEventKeyboardUp:
			if (state->keyboardUp != NULL)
				state->keyboardUp(event.a, event.b, event.c);
			break;
		case kEventSpecial:
			if (state->special != NULL)
				state->special(event.a, event.b, event.c);
			break;
		case kEventSpecialUp:
			if (state->specialUp != NULL)
				state->specialUp(event.a, event.b, event.c);
			break;
		case kEventMouse:
			if (state->mouse != NULL)
				state->mouse(event.a, event.b, event.c, event.d);
			break;
		case kEventMotion:
			if (state->motion != NULL)
				state->motion(event.a, event.b);
			break;
		case kEventPassiveMotion:
			if (state->passiveMotion != NULL)
				state->passiveMotion(event.a, event.b);
			break;
		case kEventEntry:
			if (state->entry != NULL)
				state->entry(event.a);
			break;
		case kEventVisibility:
			if (state->windowStatus != NULL) {
				state->windowStatus(event.a != 0
					? GLUT_FULLY_RETAINED : GLUT_HIDDEN);
			} else if (state->visibility != NULL)
				state->visibility(event.a);
			if (event.a != 0)
				state->needsRedisplay = true;
			break;
		case kEventMenu:
		{
			void (*func)(int) = NULL;
			{
				BAutolock _(gMenuLock);
				std::map<int, MenuDef>::iterator it = gMenus.find(event.a);
				if (it != gMenus.end())
					func = it->second.func;
			}
			if (func != NULL) {
				int previous = gCurrentMenu;
				gCurrentMenu = event.a;
				func(event.b);
				gCurrentMenu = previous;
			}
			break;
		}
		case kEventClose:
			exit(0);
	}
	gModifiers = 0;
}


void
RunTimers()
{
	bigtime_t now = system_time();
	std::vector<Timer> due;
	for (size_t i = 0; i < gTimers.size();) {
		if (gTimers[i].when <= now) {
			due.push_back(gTimers[i]);
			gTimers.erase(gTimers.begin() + i);
		} else
			i++;
	}
	for (size_t i = 0; i < due.size(); i++)
		due[i].func(due[i].value);
}


void
RunRedisplays()
{
	std::vector<int> ids;
	for (std::map<int, WindowState*>::iterator it = gWindows.begin();
			it != gWindows.end(); it++) {
		if (it->second->needsRedisplay)
			ids.push_back(it->first);
	}
	for (size_t i = 0; i < ids.size(); i++) {
		WindowState* state = FindWindow(ids[i]);
		if (state == NULL || !state->needsRedisplay)
			continue;
		state->needsRedisplay = false;
		if (state->display == NULL)
			continue;
		gCurrent = state;
		MakeCurrent(state);
		state->display();
	}
}


bool
AnyRedisplay()
{
	for (std::map<int, WindowState*>::iterator it = gWindows.begin();
			it != gWindows.end(); it++) {
		if (it->second->needsRedisplay && it->second->display != NULL)
			return true;
	}
	return false;
}


uint32
ToBGLOptions(unsigned int mode)
{
	uint32 options = BGL_RGB;
	if ((mode & GLUT_INDEX) != 0)
		options = BGL_INDEX;
	if ((mode & GLUT_DOUBLE) != 0)
		options |= BGL_DOUBLE;
	if ((mode & GLUT_ACCUM) != 0)
		options |= BGL_ACCUM;
	if ((mode & GLUT_ALPHA) != 0)
		options |= BGL_ALPHA;
	if ((mode & GLUT_DEPTH) != 0)
		options |= BGL_DEPTH;
	if ((mode & GLUT_STENCIL) != 0)
		options |= BGL_STENCIL;
	return options;
}


#define CURRENT_OR_RETURN(...) \
	if (gCurrent == NULL) { \
		fgWarning("%s: no current window", __func__); \
		return __VA_ARGS__; \
	}


}	// namespace


void
glutInit(int* argcp, char** argv)
{
	gInitialized = true;
	EnsureRuntime();

	if (argcp == NULL || argv == NULL)
		return;

	int out = 1;
	for (int i = 1; i < *argcp; i++) {
		const char* arg = argv[i];
		if (strcmp(arg, "-geometry") == 0 && i + 1 < *argcp) {
			int x, y;
			unsigned int width, height;
			const char* spec = argv[++i];
			if (sscanf(spec, "%ux%u%d%d", &width, &height, &x, &y) == 4) {
				gInitWidth = width;
				gInitHeight = height;
				gInitX = x;
				gInitY = y;
			} else if (sscanf(spec, "%ux%u", &width, &height) == 2) {
				gInitWidth = width;
				gInitHeight = height;
			}
		} else if (strcmp(arg, "-display") == 0 && i + 1 < *argcp) {
			i++;
		} else if (strcmp(arg, "-iconic") == 0) {
			gInitIconic = true;
		} else if (strcmp(arg, "-direct") == 0
			|| strcmp(arg, "-indirect") == 0
			|| strcmp(arg, "-gldebug") == 0
			|| strcmp(arg, "-sync") == 0) {
		} else
			argv[out++] = argv[i];
	}
	*argcp = out;
	argv[out] = NULL;
}


void
glutInitDisplayMode(unsigned int mode)
{
	gDisplayMode = mode;
}


void
glutInitDisplayString(const char* string)
{
	unsigned int mode = GLUT_RGB;
	if (strstr(string, "double") != NULL)
		mode |= GLUT_DOUBLE;
	if (strstr(string, "depth") != NULL)
		mode |= GLUT_DEPTH;
	if (strstr(string, "alpha") != NULL)
		mode |= GLUT_ALPHA;
	if (strstr(string, "stencil") != NULL)
		mode |= GLUT_STENCIL;
	if (strstr(string, "acc") != NULL)
		mode |= GLUT_ACCUM;
	gDisplayMode = mode;
}


void
glutInitWindowPosition(int x, int y)
{
	gInitX = x;
	gInitY = y;
}


void
glutInitWindowSize(int width, int height)
{
	gInitWidth = width;
	gInitHeight = height;
}


void
glutMainLoop(void)
{
	EnsureRuntime();

	for (;;) {
		bigtime_t timeout = B_INFINITE_TIMEOUT;
		if (gIdle != NULL || AnyRedisplay())
			timeout = 0;
		else if (!gTimers.empty()) {
			bigtime_t next = gTimers[0].when;
			for (size_t i = 1; i < gTimers.size(); i++) {
				if (gTimers[i].when < next)
					next = gTimers[i].when;
			}
			timeout = max_c(next - system_time(), 0);
		}

		if (timeout != 0)
			ReleaseGL();

		GlutEvent event;
		int32 code;
		ssize_t result;
		if (timeout == B_INFINITE_TIMEOUT)
			result = read_port(gPort, &code, &event, sizeof(event));
		else {
			result = read_port_etc(gPort, &code, &event, sizeof(event),
				B_RELATIVE_TIMEOUT, timeout);
		}

		while (result == (ssize_t)sizeof(event)) {
			Dispatch(code, event);
			result = read_port_etc(gPort, &code, &event, sizeof(event),
				B_RELATIVE_TIMEOUT, 0);
		}

		RunTimers();
		if (gIdle != NULL) {
			if (gCurrent != NULL)
				MakeCurrent(gCurrent);
			gIdle();
		}
		RunRedisplays();
	}
}


int
glutCreateWindow(const char* title)
{
	EnsureRuntime();

	BRect frame(0, 0, gInitWidth - 1, gInitHeight - 1);
	if (gInitX >= 0 && gInitY >= 0)
		frame.OffsetTo(gInitX, gInitY);
	else
		frame.OffsetTo(50 + 20 * (gNextWindow % 10),
			50 + 20 * (gNextWindow % 10));

	WindowState* state = new WindowState();
	memset(state, 0, sizeof(*state));
	state->id = gNextWindow++;
	state->window = new GlutWindow(frame, title, state->id,
		ToBGLOptions(gDisplayMode));
	state->view = state->window->View();
	gWindows[state->id] = state;

	state->window->Show();
	if (gInitIconic)
		state->window->PostMessage(kMsgIconify);

	gCurrent = state;
	MakeCurrent(state);

	GlutEvent event = {};
	event.window = state->id;
	event.a = gInitWidth;
	event.b = gInitHeight;
	PostEvent(kEventReshape, event, false);
	return state->id;
}


int
glutCreateSubWindow(int, int, int, int, int)
{
	fgWarning("glutCreateSubWindow: subwindows are not supported");
	return 0;
}


void
glutDestroyWindow(int win)
{
	WindowState* state = FindWindow(win);
	if (state == NULL)
		return;
	if (gLocked == state)
		ReleaseGL();
	if (gCurrent == state)
		gCurrent = NULL;
	gWindows.erase(win);
	state->window->Destroy();
	delete state;
}


void
glutPostRedisplay(void)
{
	CURRENT_OR_RETURN();
	gCurrent->needsRedisplay = true;
}


void
glutPostWindowRedisplay(int win)
{
	WindowState* state = FindWindow(win);
	if (state != NULL)
		state->needsRedisplay = true;
}


void
glutSwapBuffers(void)
{
	CURRENT_OR_RETURN();
	MakeCurrent(gCurrent);
	glFlush();
	gCurrent->view->SwapBuffers();
}


int
glutGetWindow(void)
{
	return gCurrent != NULL ? gCurrent->id : 0;
}


void
glutSetWindow(int win)
{
	WindowState* state = FindWindow(win);
	if (state == NULL) {
		fgWarning("glutSetWindow: bad window %d", win);
		return;
	}
	gCurrent = state;
	MakeCurrent(state);
}


void
glutSetWindowTitle(const char* title)
{
	CURRENT_OR_RETURN();
	BMessage message(kMsgSetTitle);
	message.AddString("title", title);
	PostToWindow(gCurrent, &message);
}


void
glutSetIconTitle(const char*)
{
}


static void
PostPair(uint32 what, int x, int y)
{
	CURRENT_OR_RETURN();
	BMessage message(what);
	message.AddInt32("x", x);
	message.AddInt32("y", y);
	PostToWindow(gCurrent, &message);
}


void
glutPositionWindow(int x, int y)
{
	PostPair(kMsgMove, x, y);
}


void
glutReshapeWindow(int width, int height)
{
	PostPair(kMsgResize, width, height);
}


static void
PostSimple(uint32 what)
{
	CURRENT_OR_RETURN();
	BMessage message(what);
	PostToWindow(gCurrent, &message);
}


void glutPopWindow(void) { PostSimple(kMsgPop); }
void glutPushWindow(void) { PostSimple(kMsgPush); }
void glutIconifyWindow(void) { PostSimple(kMsgIconify); }
void glutShowWindow(void) { PostSimple(kMsgShow); }
void glutHideWindow(void) { PostSimple(kMsgHide); }
void glutFullScreen(void) { PostSimple(kMsgFullScreen); }


void
glutSetCursor(int cursor)
{
	CURRENT_OR_RETURN();
	BCursorID id;
	switch (cursor) {
		case GLUT_CURSOR_INFO:
			id = B_CURSOR_ID_FOLLOW_LINK;
			break;
		case GLUT_CURSOR_DESTROY:
			id = B_CURSOR_ID_NOT_ALLOWED;
			break;
		case GLUT_CURSOR_HELP:
			id = B_CURSOR_ID_HELP;
			break;
		case GLUT_CURSOR_CYCLE:
			id = B_CURSOR_ID_MOVE;
			break;
		case GLUT_CURSOR_WAIT:
			id = B_CURSOR_ID_PROGRESS;
			break;
		case GLUT_CURSOR_TEXT:
			id = B_CURSOR_ID_I_BEAM;
			break;
		case GLUT_CURSOR_CROSSHAIR:
		case GLUT_CURSOR_FULL_CROSSHAIR:
			id = B_CURSOR_ID_CROSS_HAIR;
			break;
		case GLUT_CURSOR_UP_DOWN:
		case GLUT_CURSOR_TOP_SIDE:
		case GLUT_CURSOR_BOTTOM_SIDE:
			id = B_CURSOR_ID_RESIZE_NORTH_SOUTH;
			break;
		case GLUT_CURSOR_LEFT_RIGHT:
		case GLUT_CURSOR_LEFT_SIDE:
		case GLUT_CURSOR_RIGHT_SIDE:
			id = B_CURSOR_ID_RESIZE_EAST_WEST;
			break;
		case GLUT_CURSOR_NONE:
			id = B_CURSOR_ID_NO_CURSOR;
			break;
		default:
			id = B_CURSOR_ID_SYSTEM_DEFAULT;
			break;
	}
	BMessage message(kMsgCursor);
	message.AddInt32("cursor", id);
	PostToWindow(gCurrent, &message);
}


void
glutWarpPointer(int, int)
{
}


int
glutCreateMenu(void (*func)(int value))
{
	BAutolock _(gMenuLock);
	int id = gNextMenu++;
	gMenus[id].func = func;
	gCurrentMenu = id;
	return id;
}


void
glutDestroyMenu(int menu)
{
	BAutolock _(gMenuLock);
	gMenus.erase(menu);
	if (gCurrentMenu == menu)
		gCurrentMenu = 0;
}


int
glutGetMenu(void)
{
	return gCurrentMenu;
}


void
glutSetMenu(int menu)
{
	BAutolock _(gMenuLock);
	if (gMenus.find(menu) != gMenus.end())
		gCurrentMenu = menu;
}


static MenuDef*
CurrentMenu()
{
	std::map<int, MenuDef>::iterator it = gMenus.find(gCurrentMenu);
	if (it == gMenus.end()) {
		fgWarning("no current menu");
		return NULL;
	}
	return &it->second;
}


static void
SetMenuItem(int item, const char* label, int value, bool isSubMenu)
{
	BAutolock _(gMenuLock);
	MenuDef* menu = CurrentMenu();
	if (menu == NULL)
		return;
	MenuItemDef def;
	def.label = label;
	def.value = value;
	def.isSubMenu = isSubMenu;
	if (item == 0)
		menu->items.push_back(def);
	else if (item >= 1 && item <= (int)menu->items.size())
		menu->items[item - 1] = def;
}


void
glutAddMenuEntry(const char* label, int value)
{
	SetMenuItem(0, label, value, false);
}


void
glutAddSubMenu(const char* label, int submenu)
{
	SetMenuItem(0, label, submenu, true);
}


void
glutChangeToMenuEntry(int item, const char* label, int value)
{
	if (item > 0)
		SetMenuItem(item, label, value, false);
}


void
glutChangeToSubMenu(int item, const char* label, int submenu)
{
	if (item > 0)
		SetMenuItem(item, label, submenu, true);
}


void
glutRemoveMenuItem(int item)
{
	BAutolock _(gMenuLock);
	MenuDef* menu = CurrentMenu();
	if (menu != NULL && item >= 1 && item <= (int)menu->items.size())
		menu->items.erase(menu->items.begin() + item - 1);
}


void
glutAttachMenu(int button)
{
	CURRENT_OR_RETURN();
	if (button >= 0 && button < 3)
		static_cast<GlutView*>(gCurrent->view)->SetMenu(button, gCurrentMenu);
}


void
glutDetachMenu(int button)
{
	CURRENT_OR_RETURN();
	if (button >= 0 && button < 3)
		static_cast<GlutView*>(gCurrent->view)->SetMenu(button, 0);
}


#define WINDOW_CALLBACK(name, field, signature) \
	void name signature \
	{ \
		CURRENT_OR_RETURN(); \
		gCurrent->field = func; \
	}

WINDOW_CALLBACK(glutDisplayFunc, display, (void (*func)(void)))
WINDOW_CALLBACK(glutReshapeFunc, reshape, (void (*func)(int, int)))
WINDOW_CALLBACK(glutKeyboardFunc, keyboard,
	(void (*func)(unsigned char, int, int)))
WINDOW_CALLBACK(glutKeyboardUpFunc, keyboardUp,
	(void (*func)(unsigned char, int, int)))
WINDOW_CALLBACK(glutSpecialFunc, special, (void (*func)(int, int, int)))
WINDOW_CALLBACK(glutSpecialUpFunc, specialUp, (void (*func)(int, int, int)))
WINDOW_CALLBACK(glutMouseFunc, mouse, (void (*func)(int, int, int, int)))
WINDOW_CALLBACK(glutMotionFunc, motion, (void (*func)(int, int)))
WINDOW_CALLBACK(glutPassiveMotionFunc, passiveMotion,
	(void (*func)(int, int)))
WINDOW_CALLBACK(glutEntryFunc, entry, (void (*func)(int)))
WINDOW_CALLBACK(glutVisibilityFunc, visibility, (void (*func)(int)))
WINDOW_CALLBACK(glutWindowStatusFunc, windowStatus, (void (*func)(int)))


void
glutIdleFunc(void (*func)(void))
{
	gIdle = func;
}


void
glutTimerFunc(unsigned int millis, void (*func)(int value), int value)
{
	if (func == NULL)
		return;
	Timer timer;
	timer.when = system_time() + (bigtime_t)millis * 1000;
	timer.func = func;
	timer.value = value;
	gTimers.push_back(timer);
}


void
glutMenuStateFunc(void (*func)(int state))
{
	gMenuState = func;
}


void
glutMenuStatusFunc(void (*func)(int status, int x, int y))
{
	gMenuStatus = func;
}


int
glutGet(GLenum type)
{
	GLint value = 0;
	switch (type) {
		case GLUT_WINDOW_X:
			return gCurrent != NULL ? (int)gCurrent->window->fX : 0;
		case GLUT_WINDOW_Y:
			return gCurrent != NULL ? (int)gCurrent->window->fY : 0;
		case GLUT_WINDOW_WIDTH:
			return gCurrent != NULL ? (int)gCurrent->window->fWidth : 0;
		case GLUT_WINDOW_HEIGHT:
			return gCurrent != NULL ? (int)gCurrent->window->fHeight : 0;
		case GLUT_WINDOW_PARENT:
		case GLUT_WINDOW_NUM_CHILDREN:
		case GLUT_WINDOW_COLORMAP_SIZE:
		case GLUT_WINDOW_NUM_SAMPLES:
		case GLUT_WINDOW_STEREO:
		case GLUT_WINDOW_CURSOR:
			return 0;
		case GLUT_WINDOW_FORMAT_ID:
			return gCurrent != NULL ? 1 : 0;
		case GLUT_WINDOW_BUFFER_SIZE:
		{
			GLint bits[4] = {};
			glGetIntegerv(GL_RED_BITS, &bits[0]);
			glGetIntegerv(GL_GREEN_BITS, &bits[1]);
			glGetIntegerv(GL_BLUE_BITS, &bits[2]);
			glGetIntegerv(GL_ALPHA_BITS, &bits[3]);
			return bits[0] + bits[1] + bits[2] + bits[3];
		}
		case GLUT_WINDOW_STENCIL_SIZE:
			glGetIntegerv(GL_STENCIL_BITS, &value);
			return value;
		case GLUT_WINDOW_DEPTH_SIZE:
			glGetIntegerv(GL_DEPTH_BITS, &value);
			return value;
		case GLUT_WINDOW_RED_SIZE:
			glGetIntegerv(GL_RED_BITS, &value);
			return value;
		case GLUT_WINDOW_GREEN_SIZE:
			glGetIntegerv(GL_GREEN_BITS, &value);
			return value;
		case GLUT_WINDOW_BLUE_SIZE:
			glGetIntegerv(GL_BLUE_BITS, &value);
			return value;
		case GLUT_WINDOW_ALPHA_SIZE:
			glGetIntegerv(GL_ALPHA_BITS, &value);
			return value;
		case GLUT_WINDOW_ACCUM_RED_SIZE:
			glGetIntegerv(GL_ACCUM_RED_BITS, &value);
			return value;
		case GLUT_WINDOW_ACCUM_GREEN_SIZE:
			glGetIntegerv(GL_ACCUM_GREEN_BITS, &value);
			return value;
		case GLUT_WINDOW_ACCUM_BLUE_SIZE:
			glGetIntegerv(GL_ACCUM_BLUE_BITS, &value);
			return value;
		case GLUT_WINDOW_ACCUM_ALPHA_SIZE:
			glGetIntegerv(GL_ACCUM_ALPHA_BITS, &value);
			return value;
		case GLUT_WINDOW_DOUBLEBUFFER:
		{
			GLboolean flag = GL_FALSE;
			glGetBooleanv(GL_DOUBLEBUFFER, &flag);
			return flag;
		}
		case GLUT_WINDOW_RGBA:
		{
			GLboolean flag = GL_TRUE;
			glGetBooleanv(GL_RGBA_MODE, &flag);
			return flag;
		}
		case GLUT_SCREEN_WIDTH:
		case GLUT_SCREEN_HEIGHT:
		case GLUT_SCREEN_WIDTH_MM:
		case GLUT_SCREEN_HEIGHT_MM:
		{
			EnsureRuntime();
			BScreen screen;
			BRect frame = screen.Frame();
			int width = frame.IntegerWidth() + 1;
			int height = frame.IntegerHeight() + 1;
			if (type == GLUT_SCREEN_WIDTH)
				return width;
			if (type == GLUT_SCREEN_HEIGHT)
				return height;
			return (int)((type == GLUT_SCREEN_WIDTH_MM ? width : height)
				* 25.4 / 96.0);
		}
		case GLUT_MENU_NUM_ITEMS:
		{
			BAutolock _(gMenuLock);
			std::map<int, MenuDef>::iterator it = gMenus.find(gCurrentMenu);
			return it != gMenus.end() ? (int)it->second.items.size() : 0;
		}
		case GLUT_DISPLAY_MODE_POSSIBLE:
			return (gDisplayMode & (GLUT_STEREO | GLUT_LUMINANCE)) == 0;
		case GLUT_INIT_WINDOW_X:
			return gInitX;
		case GLUT_INIT_WINDOW_Y:
			return gInitY;
		case GLUT_INIT_WINDOW_WIDTH:
			return gInitWidth;
		case GLUT_INIT_WINDOW_HEIGHT:
			return gInitHeight;
		case GLUT_INIT_DISPLAY_MODE:
			return gDisplayMode;
		case GLUT_ELAPSED_TIME:
			if (gStartTime == 0)
				gStartTime = system_time();
			return (int)((system_time() - gStartTime) / 1000);
	}
	return -1;
}


int
glutDeviceGet(GLenum)
{
	return 0;
}


int
glutGetModifiers(void)
{
	return gModifiers;
}


int
glutExtensionSupported(const char* name)
{
	const char* extensions = (const char*)glGetString(GL_EXTENSIONS);
	if (name == NULL || extensions == NULL || *name == '\0'
		|| strchr(name, ' ') != NULL)
		return 0;

	size_t length = strlen(name);
	const char* start = extensions;
	while ((start = strstr(start, name)) != NULL) {
		bool atStart = start == extensions || start[-1] == ' ';
		char end = start[length];
		if (atStart && (end == ' ' || end == '\0'))
			return 1;
		start += length;
	}
	return 0;
}
