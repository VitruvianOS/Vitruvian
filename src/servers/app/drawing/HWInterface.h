/*
 * Copyright 2005-2012, Haiku.
 * Copyright 2026, Dario Casalinuovo.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		Stephan Aßmus <superstippi@gmx.de>
 */
#ifndef HW_INTERFACE_H
#define HW_INTERFACE_H


#include <AutoDeleter.h>
#include <Accelerant.h>
#include <GraphicsCard.h>
#include <List.h>
#include <Locker.h>
#include <OS.h>
#include <Region.h>

#include <video_overlay.h>

#include <map>
#include <new>

#include "IntRect.h"
#include "BRWLocker.h"
#include "ServerCursor.h"


class BString;
struct DisplayProfile;
struct DisplayPolicy;
class DrawingEngine;
class EventStream;
class Overlay;
class OverlayPlane;
class RenderingBuffer;
class ServerBitmap;

struct gbm_device;


class HWInterfaceListener {
public:
								HWInterfaceListener();
	virtual						~HWInterfaceListener();

	virtual	void				FrameBufferChanged() {};
		// Informs a downstream DrawingEngine of a changed framebuffer.

	virtual	void				ScreenChanged(HWInterface* interface) {};
		// Informs an upstream client of a changed screen configuration.

	virtual	void				FrameCommitted(HWInterface* interface,
									const BRect& frame) {};
		// Informs output add-on capture of freshly composited pixels;
		// called with the interface locked, listeners must not re-lock.
};


class HWInterface : protected BRWLocker {
public:
								HWInterface();
	virtual						~HWInterface();

	// locking
			bool				LockParallelAccess() { return ReadLock(); }
#if DEBUG
			bool				IsParallelAccessLocked() const
									{ return IsReadLocked(); }
#endif
			void				UnlockParallelAccess() { ReadUnlock(); }

			bool				LockExclusiveAccess() { return WriteLock(); }
			bool				IsExclusiveAccessLocked()
									{ return IsWriteLocked(); }
			void				UnlockExclusiveAccess() { WriteUnlock(); }

	// You need to WriteLock
	virtual	status_t			Initialize();
	virtual	status_t			Shutdown() = 0;
	virtual status_t			InitCheck() const { return B_OK; }

	// allocating a DrawingEngine attached to this HWInterface
	virtual	DrawingEngine*		CreateDrawingEngine();

	// creating an event stream specific for this HWInterface
	// returns NULL when there is no specific event stream necessary
	virtual	EventStream*		CreateEventStream();

	// screen mode stuff
	virtual	status_t			SetMode(const display_mode& mode) = 0;
	virtual	void				GetMode(display_mode* mode) = 0;
	// Refresh period in microseconds of the fastest output showing
	// frame (desktop coordinates); the mode's one on single output backends.
	virtual	bigtime_t			RefreshPeriod(const BRect& frame);

	// Capabilities, current choices and measurements; read only.
	virtual	void				GetDisplayProfile(DisplayProfile& profile);
	// Choices the backend makes, each with its reason; cheap, no I/O.
	virtual	void				GetDisplayPolicy(DisplayPolicy& policy);
			bool				SwapChainsEnabled();
	virtual status_t			GetDeviceInfo(accelerant_device_info* info) = 0;
	virtual status_t			GetModeList(display_mode** _modeList,
									uint32* _count) = 0;
	virtual status_t			GetPixelClockLimits(display_mode* mode,
									uint32* _low, uint32* _high) = 0;
	virtual status_t			GetTimingConstraints(display_timing_constraints*
									constraints) = 0;
	virtual status_t			ProposeMode(display_mode* candidate,
									const display_mode* low,
									const display_mode* high) = 0;
	virtual	status_t			GetPreferredMode(display_mode* mode);
	virtual status_t			GetMonitorInfo(monitor_info* info);

	// The user's rotation, 0..3 as DRM_MODE_PANEL_ORIENTATION_*, relative
	// to how the panel is mounted: NORMAL is upright as the device is held.
	virtual	int32				PanelOrientation() const { return 0; }
	// -1 is the same as NORMAL; B_UNSUPPORTED backends hide the control.
	virtual	status_t			SetPanelOrientation(int32)
									{ return B_UNSUPPORTED; }
	// What the scanout applies: the mounting composed with the user's
	// rotation. Devices glued to the panel are mapped through this.
	virtual	int32				PanelScanoutOrientation() const
									{ return PanelOrientation(); }

	// B_PANEL_REFLECTION_*; NONE unless overridden. No auto-detected state.
	virtual	int32				PanelReflection() const { return 0; }
	virtual	status_t			SetPanelReflection(int32)
									{ return B_UNSUPPORTED; }

	virtual sem_id				RetraceSemaphore() = 0;
	virtual status_t			WaitForRetrace(
									bigtime_t timeout = B_INFINITE_TIMEOUT) = 0;

	virtual status_t			SetDPMSMode(uint32 state) = 0;
	virtual uint32				DPMSMode() = 0;
	virtual uint32				DPMSCapabilities() = 0;

	virtual status_t			SetBrightness(float) = 0;
	virtual status_t			GetBrightness(float*) = 0;

	// Color temperature (Kelvin).  6500 = neutral; lower = warmer,
	// higher = cooler.  B_NOT_SUPPORTED when the output cannot do it.
	virtual status_t			SetTemperature(float kelvin)
									{ return B_NOT_SUPPORTED; }
	virtual status_t			GetTemperature(float* kelvin)
									{ return B_NOT_SUPPORTED; }

	// Connector name as the kernel names it (HDMI-A-1, eDP-1, ...).
	virtual status_t			GetConnectorName(BString& name)
									{ return B_NOT_SUPPORTED; }

	// True for the screen of a laptop's own display; touch devices glued to
	// it are mapped to it alone.
	virtual	bool				IsInternalPanel() const { return false; }

	// Where this output sits on the desktop all outputs share.
	virtual	BPoint				Origin() const { return B_ORIGIN; }
	virtual	status_t			SetOrigin(BPoint origin)
									{ return B_NOT_SUPPORTED; }

	virtual status_t			GetAccelerantPath(BString& path);
	virtual status_t			GetDriverPath(BString& path);

	virtual	void				OnSeatEnabled();
	virtual	void				OnSeatDisabled();

	// cursor handling (these do their own Read/Write locking)
			ServerCursorReference Cursor() const;
			ServerCursorReference CursorAndDragBitmap() const;
	virtual	void				SetCursor(ServerCursor* cursor);
	virtual	void				SetCursorVisible(bool visible);
			bool				IsCursorVisible() const;
	virtual	void				ObscureCursor();
	virtual	void				MoveCursorTo(float x, float y);
			BPoint				CursorPosition();

	virtual	void				SetDragBitmap(const ServerBitmap* bitmap,
									const BPoint& offsetFromCursor);

	// overlay support
	virtual overlay_token		AcquireOverlayChannel();
	virtual void				ReleaseOverlayChannel(overlay_token token);

	// Hardware overlay plane claim (DRM direct scanout). Returns
	// B_UNSUPPORTED when the backend has no plane support, B_BUSY when
	// every plane is taken; callers must fall back to CPU compositing.
	virtual status_t			AcquireOverlayPlane(color_space space,
									uint32 width, uint32 height,
									OverlayPlane** _plane);
	virtual void				ReleaseOverlayPlane(OverlayPlane* plane);
	// Adaptive refresh, where the display and driver have it.
	virtual	status_t			SetVariableRefresh(bool /*enable*/)
									{ return B_UNSUPPORTED; }
	virtual	bool				VariableRefreshSupported() const
									{ return false; }

	// Scans a GBM-backed bitmap out on a plane without copying.
	// The plane belongs to the output that wholly contains destination;
	// an empty destination means the first output.
	virtual status_t			AcquireOverlayPlaneForBitmap(
									ServerBitmap* bitmap,
									OverlayPlane** _plane,
									const BRect& destination = BRect());
	// Puts the first buffer of a chain on the primary plane of the output
	// the destination fills; the rest join with AddBuffer(). B_UNSUPPORTED
	// or B_BUSY leave the desktop as it was.
	virtual status_t			AcquireScanoutForBitmap(ServerBitmap* bitmap,
									OverlayPlane** _plane,
									const BRect& destination);
	// The GPU draws the desktop and the buffer, clipped to the visible
	// region of the destination, into the frame; several chains may share it.
	virtual status_t			AcquireComposeForBitmap(ServerBitmap* bitmap,
									OverlayPlane** _plane,
									const BRect& destination,
									const BRegion& visible);
	virtual void				ReleaseScanout(OverlayPlane* plane);
	// Returns once no listener callback is running; a listener may be
	// freed after it. Callers hold no lock a callback takes.
	virtual void				WaitOverlayNotifications() {}
	// Whether a chain of this size could fill an output.
	virtual	bool				ScanoutCapable(int32 /*width*/,
									int32 /*height*/)
									{ return false; }
	// Desktop rect of the output that wholly contains where (the first
	// output for an empty one); invalid when none does.
	virtual	BRect				OverlayOutputFrame(
									const BRect& where = BRect())
									{ return BRect(); }
	// Whether the output holding where has a plane for linear XRGB.
	virtual	bool				HasOverlayPlane(const BRect& where = BRect())
									{ return false; }

	// The modifiers the planes of the output holding where scan out for the
	// format, the primary plane's too when the chain could fill the output;
	// 0 when there is nothing to say.
	virtual	int32				ScanoutModifiers(const BRect& /*where*/,
									uint32 /*fourcc*/, bool /*primary*/,
									uint64* /*modifiers*/, int32 /*max*/)
									{ return 0; }

	virtual status_t			GetOverlayRestrictions(const Overlay* overlay,
									overlay_restrictions* restrictions);
	virtual bool				CheckOverlayRestrictions(int32 width,
									int32 height, color_space colorSpace);
	virtual const overlay_buffer* AllocateOverlayBuffer(int32 width,
									int32 height, color_space space);
	virtual void				FreeOverlayBuffer(const overlay_buffer* buffer);

	virtual void				ConfigureOverlay(Overlay* overlay);
	virtual void				HideOverlay(Overlay* overlay);

	// The GBM device of the driving DRM fd, when the backend has one.
	// BitmapManager uses it to back B_BITMAP_SUPPORTS_GBM bitmaps with
	// buffer objects; NULL means "no GBM", and allocation falls through
	// to shared memory.
	virtual	struct gbm_device*	GbmDevice() { return NULL; }
	// The device of the card that scans out where; GbmDevice() when it is
	// not wholly on one output.
	virtual	struct gbm_device*	GbmDeviceFor(const BRect& /*where*/)
									{ return GbmDevice(); }

	// system_time() of the last completed flip; 0 when not known.
	virtual	bigtime_t			LastFlipTime() const { return 0; }

	// frame buffer access (you need to ReadLock!)
			RenderingBuffer*	DrawingBuffer() const;
	virtual	RenderingBuffer*	FrontBuffer() const = 0;
	virtual	RenderingBuffer*	BackBuffer() const = 0;
	virtual	bool				IsDoubleBuffered() const = 0;

	// Invalidate is used for scheduling an area for updating
	virtual	status_t			InvalidateRegion(const BRegion& region);
	virtual	status_t			Invalidate(const BRect& frame);
	// Publishing copies a finished region of the drawing buffer to what
	// the output shows; drawing threads call it, never the output thread.
	virtual	status_t			Publish(const BRegion& region);
	// Names the publishes of the calling thread for VOS_COMPOSE_HOLD_STATS.
	static	void				SetPublishKind(const char* kind);
			void				_TracePublish(const BRect& frame,
									const char* kind);
	// Invalidations of the calling thread wait for EndPublishBatch().
	// True when this call opened the batch.
	virtual	bool				BeginPublishBatch();
	virtual	void				EndPublishBatch();
	// Takes the parallel access itself; drops the batch when that fails,
	// so the thread never stays batched.
			void				FinishPublishBatch();
	// Publishes region at FlushPublish(owner), or after maxAge.
	// Screen coordinates; a repeated call replaces the owner's region.
	virtual	void				DeferPublish(const void* owner,
									const BRegion& region, bigtime_t maxAge);
	virtual	void				FlushPublish(const void* owner);
			void				CancelPublish(const void* owner);
	// A window between BeginUpdate and EndUpdate: others do not publish
	// its region. Its own EndUpdate (publish) or ExpirePublishes() does.
			void				BeginUpdateRegion(const void* owner,
									const BRegion& region);
			void				EndUpdateRegion(const void* owner,
									bool publish);
			// Output thread; parallel access must be held.
			void				ExpirePublishes();
			bool				HasDeferredPublish();
			// When the first deferred or held region expires, 0 when none.
			bigtime_t			NextPublishDeadline(bool* held);
	// Called when a deferral or hold is added; wakes the output thread.
	virtual	void				WakePublisher() {}
	// What the output shows, for reading back.
	virtual	RenderingBuffer*	PublishedBuffer() const;
			void				NoteBatchTimeout()
									{ atomic_add(&fStatBatchTimeouts, 1); }
			uint32				TakeBatchTimeouts()
									{ return (uint32)atomic_get_and_set(
										&fStatBatchTimeouts, 0); }
			void				TakePublishStats(uint32& rects,
									uint32& batches, uint32& timeouts);
	// while CopyBackToFront() actually performs the operation
	virtual	status_t			CopyBackToFront(const BRect& frame);
	virtual	status_t			CopyBackToFront(const BRegion& region);

protected:
	virtual	void				_CopyBackToFront(/*const*/ BRegion& region);

public:
	// TODO: Just a quick and primitive way to get single buffered mode working.
	// Later, the implementation should be smarter, right now, it will
	// draw the cursor for almost every drawing operation.
	// It seems to me BeOS hides the cursor (in laymans words) before
	// BView::Draw() is called (if the cursor is within that views clipping region),
	// then, after all drawing commands that triggered have been carried out,
	// it shows the cursor again. This approach would have the advantage of
	// the code not cluttering/slowing down DrawingEngine.
	// For now, we hide the cursor for any drawing operation that has
	// a bounding box containing the cursor (in DrawingEngine) so
	// the cursor hiding is completely transparent from code using DrawingEngine.
	// ---
	// NOTE: Investigate locking for these! The client code should already hold a
	// ReadLock, but maybe these functions should acquire a WriteLock!
			bool				HideFloatingOverlays(const BRect& area);
			bool				HideFloatingOverlays();
			void				ShowFloatingOverlays();

	// Listener support
			bool				AddListener(HWInterfaceListener* listener);
			void				RemoveListener(HWInterfaceListener* listener);

protected:
	// implement this in derived classes
	virtual	void				_DrawCursor(IntRect area) const;

	// does the actual transfer and handles color space conversion
	// virtual: rotated scanouts must write physical coordinates
	virtual	void				_CopyToFront(uint8* src, uint32 srcBPR, int32 x,
									int32 y, int32 right, int32 bottom) const;

	// Transfer into a specific buffer; the panned fbdev backend writes
	// into a hidden page of the mapping, not into the displayed one.
			void				_CopyToBuffer(RenderingBuffer* buffer,
									uint8* src, uint32 srcBPR, int32 x,
									int32 y, int32 right, int32 bottom) const;

			IntRect				_CursorFrame() const;
			void				_RestoreCursorArea() const;
			void				_AdoptDragBitmap();

			void				_NotifyFrameBufferChanged();
			void				_NotifyScreenChanged();
			void				_NotifyFrameCommitted(const BRect& frame);

	static	bool				_IsValidMode(const display_mode& mode);

			// If we draw the cursor somewhere in the drawing buffer,
			// we need to backup its contents before drawing, so that
			// we can restore that area when the cursor needs to be
			// drawn somewhere else.
			struct buffer_clip {
				buffer_clip(int32 width, int32 height)
				{
					bpr = width * 4;
					if (bpr > 0 && height > 0)
						buffer = new(std::nothrow) uint8[bpr * height];
					else
						buffer = NULL;
					left = 0;
					top = 0;
					right = -1;
					bottom = -1;
					cursor_hidden = true;
				}

				~buffer_clip()
				{
					delete[] buffer;
				}

				uint8*			buffer;
				int32			left;
				int32			top;
				int32			right;
				int32			bottom;
				int32			bpr;
				bool			cursor_hidden;
			};

			ObjectDeleter<buffer_clip>
								fCursorAreaBackup;
	mutable	BLocker				fFloatingOverlaysLock;

			struct DeferredPublish {
				BRegion			region;
				bigtime_t		at;
				bigtime_t		maxAge;
			};
			struct UpdateHold {
				BRegion			region;
				thread_id		thread;
				bigtime_t		at;
			};
			bool				_HoldUpdating(const BRect& frame,
									BRegion& rest);
			status_t			_InvalidateNow(const BRect& frame);
			BLocker				fPublishLock;
			std::map<const void*, UpdateHold> fUpdating;
			BRegion				fHeld;
			std::map<const void*, DeferredPublish> fDeferred;
			bool				fDefersPublish;
			bool				fTracePublish;
			int32				fStatRects;
			int32				fStatBatches;
			int32				fStatTimeouts;
			int32				fStatBatchTimeouts;

			ServerCursorReference
								fCursor;
			BReference<ServerBitmap>
								fDragBitmap;
			BPoint				fDragBitmapOffset;
			ServerCursorReference
								fCursorAndDragBitmap;
			bool				fCursorVisible;
			bool				fCursorObscured;
			bool				fHardwareCursorEnabled;
			BPoint				fCursorLocation;

			BRect				fTrackingRect;

			int					fVGADevice;

private:
			BList				fListeners;
};

#endif // HW_INTERFACE_H
