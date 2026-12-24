/*
 * Copyright 2001-2020, Haiku.
 * Copyright 2026, Dario Casalinuovo.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		Adrian Oanca, adioanca@cotty.iren.ro
 *		Stephan Aßmus, superstippi@gmx.de
 *		Axel Dörfler, axeld@pinc-software.de
 *		Andrej Spielmann, andrej.spielmann@seh.ox.ac.uk
 *		Brecht Machiels, brecht@mos6581.org
 *		Clemens Zeidler, haiku@clemens-zeidler.de
 *		Joseph Groover, looncraz@looncraz.net
 *		Tri-Edge AI
 *		Jacob Secunda, secundja@gmail.com
 */
#ifndef DESKTOP_H
#define DESKTOP_H


#include <AutoDeleter.h>
#include <Autolock.h>
#include <InterfaceDefs.h>
#include <List.h>
#include <Menu.h>
#include <ObjectList.h>
#include <Region.h>
#include <String.h>
#include <Window.h>

#include <ServerProtocolStructs.h>

#include <PointerControlCore.h>

#include "CursorManager.h"
#include "DelayedMessage.h"
#include "DesktopListener.h"
#include "DecorManager.h"
#include "DesktopSettings.h"
#include "DisplayChangeTracker.h"
#include "EventDispatcher.h"
#include "MessageLooper.h"
#include "BRWLocker.h"
#include "Screen.h"
#include "ScreenManager.h"
#include "ServerCursor.h"
#include "StackAndTile.h"
#include "VirtualScreen.h"
#include "WindowList.h"
#include "Workspace.h"
#include "WorkspacePrivate.h"


class BMessage;
class BMessenger;

class DecorAddOn;
class DrawingEngine;
class HWInterface;
class ServerApp;
class Window;
class WorkspacesView;
struct server_read_only_memory;

namespace BPrivate {
	class LinkSender;
};


// Live state captured when an unconfirmed display change begins; the
// revert applies it wholesale when the deadline fires.
struct screen_change_snapshot {
			int32				rotation;
			int32				reflection;
			int32				columns;
			int32				rows;
			int32				modeCount;
			display_mode		modes[kMaxWorkspaces];
			bool				hasModes[kMaxWorkspaces];

			// Every screen: place, transform and current mode.
			enum { kMaxScreens = 8 };
			int32				screenCount;
			int32				screenIDs[kMaxScreens];
			float				originX[kMaxScreens];
			float				originY[kMaxScreens];
			int32				rotations[kMaxScreens];
			int32				reflections[kMaxScreens];
			display_mode		screenModes[kMaxScreens];
			int32				mainScreen;
			int32				disabledCount;
			char				disabled[kMaxScreens][32];
};


class PowerManager;
class Desktop : public DesktopObservable, public MessageLooper,
	public ScreenOwner {
public:
								Desktop(uid_t userID,
									const char* targetScreen);
	virtual						~Desktop();

			void				RegisterListener(DesktopListener* listener);

			status_t			Init();

			uid_t				UserID() const { return fUserID; }
			const char*			TargetScreen() { return fTargetScreen; }
	virtual port_id				MessagePort() const { return fMessagePort; }
			area_id				SharedReadOnlyArea() const
									{ return fSharedReadOnlyArea; }

			::EventDispatcher&	EventDispatcher() { return fEventDispatcher; }

			void				BroadcastToAllApps(int32 code);
			void				BroadcastToAllWindows(int32 code);

			int32				GetAllWindowTargets(DelayedMessage& message);
			int32				GetAllAppTargets(DelayedMessage& message);

			filter_result		KeyEvent(uint32 what, int32 key,
									int32 modifiers);
	// Locking
			bool				LockSingleWindow()
									{ return fWindowLock.ReadLock(); }
			void				UnlockSingleWindow()
									{ fWindowLock.ReadUnlock(); }

			bool				LockAllWindows()
									{ return fWindowLock.WriteLock(); }
			void				UnlockAllWindows()
									{ fWindowLock.WriteUnlock(); }

			const BRWLocker&	WindowLocker() { return fWindowLock; }

	// Mouse and cursor methods

			void				SetCursor(ServerCursor* cursor);
			ServerCursorReference Cursor() const;
			void				SetManagementCursor(ServerCursor* newCursor);

			void				SetLastMouseState(const BPoint& position,
									int32 buttons, Window* windowUnderMouse);
									// for use by the mouse filter only
									// both mouse position calls require
									// the Desktop object to be locked
									// already
			void				GetLastMouseState(BPoint* position,
									int32* buttons) const;
									// for use by ServerWindow

			CursorManager&		GetCursorManager() { return fCursorManager; }

	// Screen and drawing related methods

			status_t			SetScreenMode(int32 workspace, int32 id,
									const display_mode& mode, bool makeDefault);
			status_t			GetScreenMode(int32 workspace, int32 id,
									display_mode& mode);
			status_t			GetScreenFrame(int32 workspace, int32 id,
									BRect& frame);
			void				RevertScreenModes(uint32 workspaces);

			status_t			SetBrightness(int32 id, float brightness);
			status_t			SetRotation(int32 id, int32 rotation);
			int32				Rotation(int32 id) const;
			status_t			SetReflection(int32 id, int32 reflection);
			int32				Reflection(int32 id) const;
			status_t			SetTemperature(int32 id, float kelvin);

			// Clients know the main screen as B_MAIN_SCREEN_ID; this
			// swaps that id with the real one, both ways.
			enum { kMaxLayoutScreens = 8 };
			int32				MapScreenID(int32 id) const;
			void				UpdateInputBounds();
			status_t			SetMainScreen(int32 id);
			int32				MainScreen() const
									{ return fMainScreenID; }
			status_t			SetScreenLayout(const int32* ids,
									const BPoint* origins, int32 count);
			status_t			SetOutputEnabled(const char* name,
									bool enabled);
			float				Temperature(int32 id) const;

	// Unconfirmed display change: the deadline lives here so that the
	// revert does not depend on the client surviving.
			status_t			BeginScreenChange(team_id owner);
			status_t			ConfirmScreenChange(team_id owner);
			status_t			CancelScreenChange(team_id owner);
			void				ScreenChangeOwnerDied(team_id owner);

			BRWLocker&		ScreenLocker() { return fScreenLock; }

			status_t			LockDirectScreen(team_id team);
			status_t			UnlockDirectScreen(team_id team);

			const ::VirtualScreen& VirtualScreen() const
									{ return fVirtualScreen; }
			DrawingEngine*		GetDrawingEngine() const
									{ return fVirtualScreen.DrawingEngine(); }
			::HWInterface*		HWInterface() const
									{ return fVirtualScreen.HWInterface(); }

			void				RebuildAndRedrawAfterWindowChange(
									Window* window, BRegion& dirty);
									// the window lock must be held when calling
									// this function

	// ScreenOwner implementation
	virtual	void				ScreenRemoved(Screen* screen);
	virtual	void				ScreenAdded(Screen* screen);
	virtual	void				ScreenChanged(Screen* screen);
	virtual	bool				ReleaseScreen(Screen* screen) { return false; }

	// Workspace methods

			void				SetWorkspaceAsync(int32 index,
									bool moveFocusWindow = false);
			void				SetWorkspace(int32 index,
									bool moveFocusWindow = false);
			int32				CurrentWorkspace()
									{ return fCurrentWorkspace; }
			Workspace::Private&	WorkspaceAt(int32 index)
									{ return fWorkspaces[index]; }
			status_t			SetWorkspacesLayout(int32 columns, int32 rows);
			BRect				WorkspaceFrame(int32 index) const;
			int32				WorkspaceScreens(int32 index, BRect* frames,
										int32 max) const;

			void				StoreWorkspaceConfiguration(int32 index);

			void				AddWorkspacesView(WorkspacesView* view);
			void				RemoveWorkspacesView(WorkspacesView* view);

	// Window methods

			void				SelectWindow(Window* window);
			void				ActivateWindow(Window* window);
			void				SendWindowBehind(Window* window,
									Window* behindOf = NULL,
									bool sendStack = true);

			void				ShowWindow(Window* window);
			void				HideWindow(Window* window,
									bool fromMinimize = false);
			void				MinimizeWindow(Window* window, bool minimize);

	// Screen lock: only the unlock team's windows stay visible. Request*
	// return at once; kMsgDesktopLockDone ("result") reports completion.
	static const int32	kMsgDesktopLockDone = 'ldDn';
			status_t			RequestLockScreen(team_id unlockTeam,
									BMessenger completion);
			status_t			RequestUnlockScreen(BMessenger completion);
			bool				IsScreenLocked() const { return fScreenLocked; }
			bool				IsUnlockWindow(const Window* window) const;

			void				MoveWindowBy(Window* window, float x, float y,
									int32 workspace = -1);
			void				ResizeWindowBy(Window* window, float x,
									float y);
			void				SetWindowOutlinesDelta(Window* window,
									BPoint delta);
			bool				SetWindowTabLocation(Window* window,
									float location, bool isShifting);
			bool				SetWindowDecoratorSettings(Window* window,
									const BMessage& settings);

			void				SetWindowWorkspaces(Window* window,
									uint32 workspaces);

			void				AddWindow(Window* window);
			void				RemoveWindow(Window* window);

			bool				AddWindowToSubset(Window* subset,
									Window* window);
			void				RemoveWindowFromSubset(Window* subset,
									Window* window);

			void				FontsChanged(Window* window);
			void				ColorUpdated(Window* window, color_which which,
									rgb_color color);

			// Re-applies the cursor scale from DesktopSettings.
			void				RefreshCursors();
			float				_CursorScale() const;
			void				_ReinitCursors();

			void				SetWindowLook(Window* window, window_look look);
			void				SetWindowFeel(Window* window, window_feel feel);
			void				SetWindowFlags(Window* window, uint32 flags);
			void				SetWindowTitle(Window* window,
									const char* title);

			Window*				FocusWindow() const { return fFocus; }
			Window*				FrontWindow() const { return fFront; }
			Window*				BackWindow() const { return fBack; }

			Window*				WindowAt(BPoint where);

			Window*				MouseEventWindow() const
									{ return fMouseEventWindow; }
			void				SetMouseEventWindow(Window* window);

			void				SetViewUnderMouse(const Window* window,
									int32 viewToken);
			int32				ViewUnderMouse(const Window* window);

			EventTarget*		KeyboardEventTarget();

			// Pointer/keyboard grabs: one of each per desktop, owned by
			// a team and anchored to one of its windows. The secure
			// attention team suppresses both; VT chords never arrive
			// because the keyboard add-on consumes them upstream.
			status_t			AcquirePointerGrab(team_id team,
									int32 token, EventTarget* target,
									uint32 flags, const BRect& confineTo);
			status_t			ReleasePointerGrab(team_id team);
			status_t			AcquireKeyboardGrab(team_id team,
									int32 token, EventTarget* target,
									uint32 flags);
			status_t			ReleaseKeyboardGrab(team_id team);
			EventTarget*		PointerGrabTarget();
			EventTarget*		KeyboardGrabTarget();
			// While a secure-attention team holds the exclusive (the
			// authentication dialog), grabs deliver nothing; the
			// dispatcher falls back to the focus path, which the
			// secure gate then redirects.
			void				SetSecureAttentionTeam(team_id team);

			void				SetFocusWindow(Window* window = NULL);
			void				SetFocusLocked(const Window* window);

			Window*				FindWindowByClientToken(int32 token,
									team_id teamID);
			EventTarget*		FindTarget(BMessenger& messenger) const;

			void				MarkDirty(BRegion& dirtyRegion, BRegion& exposeRegion);
			void				MarkDirty(BRegion& region)
									{ return MarkDirty(region, region); }
			void				Redraw();
			void				RedrawBackground();

			bool				ReloadDecor(DecorAddOn* oldDecor);

			BRegion&			BackgroundRegion()
									{ return fBackgroundRegion; }

			void				MinimizeApplication(team_id team);
			void				BringApplicationToFront(team_id team);
			void				WindowAction(int32 windowToken, int32 action);

			void				WriteWindowList(team_id team,
									BPrivate::LinkSender& sender);
			void				WriteWindowInfo(int32 serverToken,
									BPrivate::LinkSender& sender);
			void				WriteApplicationOrder(int32 workspace,
									BPrivate::LinkSender& sender);
			void				WriteWindowOrder(int32 workspace,
									BPrivate::LinkSender& sender);

			//! The window lock must be held when accessing a window list!
			WindowList&			CurrentWindows();
			WindowList&			AllWindows();

			Window*				WindowForClientLooperPort(port_id port);

			StackAndTile*		GetStackAndTile() { return &fStackAndTile; }
private:
			WindowList&			_Windows(int32 index);

			void				_FlushPendingColors();

			void				_LaunchInputServer();
			void				_GetLooperName(char* name, size_t size);
			void				_RegisterDecorListeners();
			void				_UnregisterDecorListeners();
			void				_PrepareQuit();
			void				_DispatchMessage(int32 code,
									BPrivate::LinkReceiver &link);

			status_t			LockScreen();
			status_t			UnlockScreen();

			void				_UpdateFloating(int32 previousWorkspace = -1,
									int32 nextWorkspace = -1,
									Window* mouseEventWindow = NULL);
			void				_UpdateBack();
			void				_UpdateFront(bool updateFloating = true);
			void				_UpdateFronts(bool updateFloating = true);
			bool				_WindowHasModal(Window* window) const;
			bool				_WindowCanHaveFocus(Window* window) const;

			void				_WindowChanged(Window* window);
			void				_WindowRemoved(Window* window);

			void				_ShowWindow(Window* window,
									bool affectsOtherWindows = true);
			void				_HideWindow(Window* window);

			void				_UpdateSubsetWorkspaces(Window* window,
									int32 previousIndex = -1,
									int32 newIndex = -1);
			void				_ChangeWindowWorkspaces(Window* window,
									uint32 oldWorkspaces, uint32 newWorkspaces);
			void				_BringWindowsToFront(WindowList& windows,
									int32 list, bool wereVisible);
			Window*				_LastFocusSubsetWindow(Window* window);
			bool				_CheckSendFakeMouseMoved(
									const Window* lastWindowUnderMouse);
			void				_SendFakeMouseMoved(Window* window = NULL);

			Screen*				_DetermineScreenFor(BRect frame);
			void				_UpdateInputBounds();
			::HWInterface*		_InterfaceFor(int32 id) const;
			void				_MoveDesktopWindows(const BRect& from,
									const BRect& to);
			void				_AddOutputSettings(BMessage& settings);
			void				_StoreScreenLayout();
			void				_NotifyAllWindows();
			void				_RebuildClippingForAllWindows(
									BRegion& stillAvailableOnScreen);
			void				_TriggerWindowRedrawing(
									BRegion& dirtyRegion, BRegion& exposeRegion);
			void				_SetBackground(BRegion& background);

			status_t			_ActivateApp(team_id team);

			void				_SuspendDirectFrameBufferAccess();
			void				_ResumeDirectFrameBufferAccess();

			void				_ScreenChanged(Screen* screen);
			void				_RelayoutWindowsForScreen(Screen* screen,
									const BRect& oldFrame,
									const BRect& newFrame,
									bool byPlace = false);
			void				_SetCurrentWorkspaceConfiguration();
			void				_SetWorkspace(int32 index,
									bool moveFocusWindow = false);

			bool				_ScreenChangeStoreDeferred();
			void				_StartScreenChangeTimer();
			void				_StopScreenChangeTimer();
			void				_TakeScreenChangeSnapshot(
									screen_change_snapshot& snapshot);
			void				_RestoreScreenChange();
			void				_FinishScreenChangeRestore();
			void				_StoreScreenChange();
			static	int32			_ScreenChangeTimerEntry(void* data);
			void				_ScreenChangeTimer(uint32 generation);

private:
	friend class DesktopSettings;
	friend class LockedDesktopSettings;

			uid_t				fUserID;
			char*				fTargetScreen;
			::VirtualScreen		fVirtualScreen;
			ObjectDeleter<DesktopSettingsPrivate>
								fSettings;
			port_id				fMessagePort;
			::EventDispatcher	fEventDispatcher;
			PowerManager*		fPowerManager;
			area_id				fSharedReadOnlyArea;
			server_read_only_memory* fServerReadOnlyMemory;

			BLocker				fApplicationsLock;
			BObjectList<ServerApp> fApplications;

			sem_id				fShutdownSemaphore;
			int32				fShutdownCount;

			::Workspace::Private fWorkspaces[kMaxWorkspaces];
			BRWLocker			fScreenLock;
			BLocker				fDirectScreenLock;
			team_id				fDirectScreenTeam;
			int32				fCurrentWorkspace;
			int32				fPreviousWorkspace;

			// The real id of the screen clients know as the main one, and
			// the one the user chose, which may be unplugged right now.
			int32				fMainScreenID;
			int32				fStoredMainScreenID;
			BObjectList<BString, true>	fDisabledOutputs;

			WindowList			fAllWindows;
			WindowList			fSubsetWindows;
			WindowList			fFocusList;
			Window*				fLastWorkspaceFocus[kMaxWorkspaces];

			bool				fScreenLocked;
			team_id				fUnlockTeam;
									// janus names the locker; only that team's windows are exempt
			BList				fLockHiddenWindows;
									// windows hidden by LockScreen(); dropped in RemoveWindow

			BObjectList<WorkspacesView> fWorkspacesViews;
			BLocker				fWorkspacesLock;

			CursorManager		fCursorManager;
			ServerCursorReference fCursor;
			ServerCursorReference fManagementCursor;

			BRWLocker			fWindowLock;

			BRegion				fBackgroundRegion;
			BRegion				fScreenRegion;

			Window*				fMouseEventWindow;
			const Window*		fWindowUnderMouse;
			const Window*		fLockedFocusWindow;
			int32				fViewUnderMouse;

			BLocker				fGrabLock;
			input_grab_state	fInputGrabs;
			EventTarget*		fPointerGrabTarget;
			EventTarget*		fKeyboardGrabTarget;
			BRect				fPointerGrabRect;

			void				_ReleaseGrabsForTarget(
									EventTarget* target);
			BPoint				fLastMousePosition;
			int32				fLastMouseButtons;

			Window*				fFocus;
			Window*				fFront;
			Window*				fBack;

			StackAndTile		fStackAndTile;
			DesktopListenerList	fDecorListeners;

			BMessage			fPendingColors;

			DisplayChangeTracker	fScreenChangeTracker;
			BLocker				fScreenChangeLock;
			thread_id			fScreenChangeTimer;
			sem_id				fScreenChangeWakeup;
			bool				fScreenChangeStoreDeferred;
			screen_change_snapshot	fScreenChangeSnapshot;
};

#endif	// DESKTOP_H
