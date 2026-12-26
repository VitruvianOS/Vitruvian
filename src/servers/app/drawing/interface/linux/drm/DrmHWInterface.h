/*
 * Copyright 2021-2026, Dario Casalinuovo.
 * Distributed under the terms of the GPL License.
 */
#ifndef DRM_INTERFACE_H
#define DRM_INTERFACE_H

#include <xf86drm.h>
#include <xf86drmMode.h>
extern "C" {
#include <libseat.h>
}
#include <libudev.h>

#include <OS.h>
#include <Region.h>
#include <String.h>
#include <BFutexLocker.h>
#include <pthread.h>
#include <atomic>
#include <map>
#include <vector>

struct drm_extra_card;
struct DisplayProfile;
struct DisplayPolicy;
class SwapChainCompose;

#include "BufferAgeTracker.h"
#include "DdcCi.h"
#include "DrmBuffer.h"
#include "HWInterface.h"
#include "MallocBuffer.h"
#include "OverlayPlane.h"
#include "TTy.h"

#ifdef HAVE_GBM
extern "C" {
#include <gbm.h>
}
#endif

#include <libbacklight.h>


#if DEBUG
	#define CALLED() 			printf("CALLED %s\n",__PRETTY_FUNCTION__)
#else
  	#define CALLED() 			((void)0)
#endif


struct PlaneProps {
	uint32_t fb_id;
	uint32_t crtc_id;
	uint32_t src_x, src_y, src_w, src_h;
	uint32_t crtc_x, crtc_y, crtc_w, crtc_h;
	uint32_t fb_damage_clips;
	// Captured but never committed: the reference cursor plane (amdgpu)
	// does not advertise this property. Kept for a plane class that does.
	uint32_t rotation;
};

struct CrtcProps {
	uint32_t active;
	uint32_t mode_id;
	uint32_t vrr_enabled;
};

struct ConnProps {
	uint32_t crtc_id;
	uint32_t dpms;
};

// A cursor-plane change held back until the next frame commit, so it
// rides that commit instead of colliding with an in-flight flip (EBUSY).
struct CursorUpdate {
	bool		valid;
	uint32_t	fb_id;
	int32_t		x, y;
	uint32_t	w, h;
};

// An overlay plane change held back until the next frame commit.
struct PlaneUpdate {
	uint32_t	planeId;
	PlaneProps	props;
	bool		enable;
	uint32_t	fb_id;
	int32_t		crtcX, crtcY;
	uint32_t	crtcW, crtcH;
	uint32_t	srcX, srcY, srcW, srcH;	// 16.16
	// Nonzero: the plane's listener hears when this update is on screen.
	uint64_t	serial;
	bigtime_t	staged;
	// Where it goes: the output (0 is the first), its card and CRTC.
	uint32_t	output;
	int			fd;
	uint32_t	crtc;
};

// A staged update waiting for its commit to complete.
struct PlaneNote {
	uint32_t	planeId;
	uint64_t	serial;
	uint32_t	output;
};

class DrmHWInterface;

// DRM implementation of a claimed overlay plane; owns a dumb buffer
// bound to the plane until released.
class DrmOverlayPlane : public OverlayPlane {
public:
							DrmOverlayPlane(DrmHWInterface* interface,
								uint32_t planeId, const PlaneProps& props,
								uint32_t output, int fd, uint32_t crtc);
	virtual					~DrmOverlayPlane();

			status_t		Allocate(uint32 width, uint32 height,
								uint32 fourcc, uint32 bpp,
								color_space space);
			// Scans out an imported dma-buf; the fd stays with the caller.
			// sharedHandle is a GEM handle the exporter already holds on
			// this device fd and must not be closed here.
			status_t		Adopt(int dmabufFd, uint32 width, uint32 height,
								uint32 fourcc, uint32 stride,
								color_space space, uint32 sharedHandle = 0,
								uint64 modifier = 0);
			void			Free();
			status_t		Reapply();
			// The plane was deleted behind its user's back.
			void			Abandon();

	virtual	status_t		AddBuffer(int dmabufFd, uint32 width,
								uint32 height, uint32 fourcc, uint32 stride,
								uint32 sharedHandle, int32* _index,
								uint64 modifier = 0);
	virtual	status_t		Show(int32 index, uint64 serial,
								const BRect& source,
								const BRect& destination);
	virtual	void			SetListener(OverlayPlaneListener* listener);
			OverlayPlaneListener* Listener() const { return fListener; }

	virtual	void*			Bits() const;
	virtual	uint32			BytesPerRow() const;
	virtual	uint32			Width() const;
	virtual	uint32			Height() const;
	virtual	color_space		ColorSpace() const;
	virtual	status_t		Configure(const BRect& source,
								const BRect& destination);
	virtual	void			Disable();

			uint32_t		PlaneId() const { return fPlaneId; }
			uint32_t		Output() const { return fOutput; }
			bool			SharedDevice() const { return fSharedDevice; }
			// The buffers' device is this plane's card.
			void			SetSharedDevice(bool shared)
								{ fSharedDevice = shared; }

private:
			void			_UnbindNow();

			DrmHWInterface*	fInterface;
			int				fFd;
			uint32_t		fPlaneId;
			PlaneProps		fProps;
			uint32_t		fOutput;
			uint32_t		fCrtc;
			bool			fSharedDevice;
			uint32_t		fHandle;
			uint32_t		fFbId;
			// Buffers added after the first, and the one on show.
			struct ExtraBuffer {
				uint32_t	fbId;
				uint32_t	handle;
				bool		closeHandle;
			};
			std::vector<ExtraBuffer> fExtra;
			uint32_t		fShowFb;
			uint64_t		fSerial;
			OverlayPlaneListener* fListener;
			bool			fAdopted;
			bool			fCloseHandle;
			uint8_t*		fBits;
			uint32			fSize;
			uint32			fStride;
			uint32			fWidth;
			uint32			fHeight;
			color_space		fColorSpace;
			bool			fArmed;
			bool			fHasGeometry;
			BRect			fSource;
			BRect			fDestination;
};

// The primary plane scanning out a client's buffers instead of the desktop,
// or, composed, a layer of a frame the GPU drew from the desktop and the
// buffers of several chains.
class DrmScanout : public OverlayPlane {
public:
							DrmScanout(DrmHWInterface* interface, int fd,
								bool compose = false);
	virtual					~DrmScanout();

			status_t		Adopt(int dmabufFd, uint32 width, uint32 height,
								uint32 fourcc, uint32 stride,
								uint32 sharedHandle, int32* _index,
								uint64 modifier = 0);

	virtual	void*			Bits() const { return NULL; }
	virtual	uint32			BytesPerRow() const { return 0; }
	virtual	uint32			Width() const { return fWidth; }
	virtual	uint32			Height() const { return fHeight; }
	virtual	color_space		ColorSpace() const { return B_RGB32; }
	virtual	status_t		Configure(const BRect& source,
								const BRect& destination);
	virtual	status_t		SetVisible(const BRegion& region);
	virtual	status_t		Retarget();
	virtual	void			Disable() {}
	virtual	status_t		AddBuffer(int dmabufFd, uint32 width,
								uint32 height, uint32 fourcc, uint32 stride,
								uint32 sharedHandle, int32* _index,
								uint64 modifier = 0);
	virtual	bool			Composed() const { return fCompose; }
	virtual	status_t		Show(int32 index, uint64 serial,
								const BRect& source,
								const BRect& destination);
	virtual	void			SetListener(OverlayPlaneListener* listener)
								{ fListener = listener; }
			OverlayPlaneListener* Listener() const { return fListener; }

private:
	friend class DrmHWInterface;

			struct Buffer {
				uint32_t	fbId;
				uint32_t	handle;
				bool		closeHandle;
			};

			DrmHWInterface*	fInterface;
			int				fFd;
			std::vector<Buffer> fBuffers;
			uint32			fWidth;
			uint32			fHeight;
			OverlayPlaneListener* fListener;
			// Composed, a layer of the frame; fDirtyMutex guards these: the
			// sources in the compose object, the one shown, where and
			// through which part, the update not drawn yet, and the sources
			// of an earlier set that go with the next show.
			bool			fCompose;
			std::vector<int32> fSources;
			std::vector<int32> fRetired;
			int32			fSource;
			BRect			fComposeDest;
			BRegion			fVisible;
			// What the owner asked to show, before the destination cuts it.
			BRegion			fWanted;
			uint64_t		fSerial;
};

// A composed layer and the update it staged, reported when it is on screen.
struct LayerNote {
	DrmScanout*	layer;
	uint64_t	serial;
};

// A composed layer as the frame draws it.
struct ComposeDraw {
	int32		source;
	BRect		destination;
	BRegion		clip;
};

// A format and modifier a plane scans out (IN_FORMATS).
struct PlaneFormat {
	uint32_t	format;
	uint64_t	modifier;
};

// One discovered DRM_PLANE_TYPE_OVERLAY plane plus its claim state.
struct OverlayPlaneInfo {
	uint32_t				planeId;
	PlaneProps				props;
	uint32					possibleCrtcs;
	uint32					minWidth;
	uint32					maxWidth;
	uint32					minHeight;
	uint32					maxHeight;
	std::vector<uint32_t>	formats;
	// Empty when the plane has no IN_FORMATS.
	std::vector<PlaneFormat>	modifiers;
	DrmOverlayPlane*		claimed;
	// The output it scans out on (0 is the first), its card and CRTC.
	uint32_t				output;
	int						fd;
	uint32_t				crtcId;
};

// Values match the kernel's "panel orientation" connector property
// (drm_connector.h, DRM_MODE_PANEL_ORIENTATION_*) so a property read casts
// straight into this enum.
enum PanelOrientation {
	PANEL_ORIENTATION_NORMAL      = 0,
	PANEL_ORIENTATION_UPSIDE_DOWN = 1,
	PANEL_ORIENTATION_LEFT_UP     = 2,
	PANEL_ORIENTATION_RIGHT_UP    = 3
};

class DrmBuffer;


// A rectangle of another buffer: the part of the desktop one output shows.
class DrmBufferView : public RenderingBuffer {
public:
								DrmBufferView();

			void				SetTo(RenderingBuffer* buffer, int32 x,
									int32 y, uint32 width, uint32 height);

	virtual	status_t			InitCheck() const;
	virtual	color_space			ColorSpace() const;
	virtual	void*				Bits() const;
	virtual	uint32				BytesPerRow() const;
	virtual	uint32				Width() const;
	virtual	uint32				Height() const;

private:
			uint8*				fBits;
			uint32				fBytesPerRow;
			uint32				fWidth;
			uint32				fHeight;
			color_space			fColorSpace;
};


class DrmHWInterface : public HWInterface {
public:
								DrmHWInterface();
	virtual						~DrmHWInterface();

	virtual	status_t			Initialize();
	virtual	status_t			Shutdown();

	virtual	EventStream*		CreateEventStream();

	virtual	status_t			SetMode(const display_mode& mode);
	virtual	void				GetMode(display_mode* mode);
	virtual	bigtime_t			RefreshPeriod(const BRect& frame);
	virtual	void				GetDisplayProfile(DisplayProfile& profile);
	virtual	void				GetDisplayPolicy(DisplayPolicy& policy);
	virtual	status_t			GetPreferredMode(display_mode* mode);
			// Same mode policy, no connector probe; for the poll.
			status_t			GetPreferredModeCurrent(display_mode* mode);
	virtual	int32				PanelOrientation() const;
	virtual	status_t			SetPanelOrientation(int32 orientation);
	virtual	int32				PanelScanoutOrientation() const;
	virtual	int32				PanelReflection() const;
	virtual	status_t			SetPanelReflection(int32 reflection);

#ifdef HAVE_GBM
	virtual	struct gbm_device*	GbmDevice();
	virtual	struct gbm_device*	GbmDeviceFor(const BRect& where);
	virtual	bigtime_t			LastFlipTime() const
									{ return fLastFlipDone.load(); }
#endif

	virtual status_t			GetDeviceInfo(accelerant_device_info* info);
	virtual status_t			GetMonitorInfo(monitor_info* info);
	virtual status_t			GetFrameBufferConfig(
									frame_buffer_config& config);

	virtual status_t			GetModeList(display_mode** _modeList,
									uint32* _count);
	virtual status_t			GetPixelClockLimits(display_mode* mode,
									uint32* _low, uint32* _high);
	virtual status_t			GetTimingConstraints(display_timing_constraints*
									constraints);
	virtual status_t			ProposeMode(display_mode* candidate,
									const display_mode* low,
									const display_mode* high);

	virtual sem_id				RetraceSemaphore();
	virtual status_t			WaitForRetrace(
									bigtime_t timeout = B_INFINITE_TIMEOUT);

	virtual status_t			SetDPMSMode(uint32 state);
	virtual uint32				DPMSMode();
	virtual uint32				DPMSCapabilities();

	virtual status_t			SetBrightness(float brightness);
	virtual status_t			GetBrightness(float* brightness);

	virtual status_t			SetTemperature(float kelvin);
	virtual status_t			GetTemperature(float* kelvin);
	virtual status_t			GetConnectorName(BString& name);

	virtual	BPoint				Origin() const;
	virtual	status_t			SetOrigin(BPoint origin);

	virtual	RenderingBuffer*	FrontBuffer() const;
	virtual	RenderingBuffer*	BackBuffer() const;
	virtual	bool				IsDoubleBuffered() const;

	virtual	status_t			CopyBackToFront(const BRect& frame);
	virtual	status_t			CopyBackToFront(const BRegion& region);

	virtual	void				SetCursor(ServerCursor* cursor);
	virtual	void				SetCursorVisible(bool visible);
	virtual	void				ObscureCursor();
	virtual	RenderingBuffer*	PublishedBuffer() const;
	virtual	void				MoveCursorTo(float x, float y);
	virtual	void				_DrawCursor(IntRect area) const;

	virtual	void				SetDragBitmap(const ServerBitmap* bitmap,
									const BPoint& offsetFromCursor);

			void				_OnSessionEnable();
			void				_OnSessionDisable();

	virtual	void				OnSeatEnabled();
	virtual	void				OnSeatDisabled();

			// dma-buf import for zero-copy client buffers; the returned
			// buffer is scanout capable but not CPU mapped
			status_t			ImportDmaBuf(int dmaBufFd, uint32 fourcc,
									uint32 width, uint32 height,
									uint32 stride, DrmBuffer** _buffer);

	virtual	overlay_token		AcquireOverlayChannel();
	virtual	void				ReleaseOverlayChannel(overlay_token token);
	virtual	status_t			SetVariableRefresh(bool enable);
	virtual	bool				VariableRefreshSupported() const
									{ return fVRRSupported; }

	virtual	status_t			AcquireOverlayPlane(color_space space,
									uint32 width, uint32 height,
									OverlayPlane** _plane);
	virtual	void				ReleaseOverlayPlane(OverlayPlane* plane);
	virtual	status_t			AcquireOverlayPlaneForBitmap(
									ServerBitmap* bitmap,
									OverlayPlane** _plane,
									const BRect& destination);
	virtual	int32				ScanoutModifiers(const BRect& where,
									uint32 fourcc, bool primary,
									uint64* modifiers, int32 max);
	virtual	status_t			AcquireScanoutForBitmap(ServerBitmap* bitmap,
									OverlayPlane** _plane,
									const BRect& destination);
	virtual status_t			AcquireComposeForBitmap(ServerBitmap* bitmap,
									OverlayPlane** _plane,
									const BRect& destination,
									const BRegion& visible);
	virtual	void				ReleaseScanout(OverlayPlane* plane);
	virtual	void				WaitOverlayNotifications();
	virtual	bool				ScanoutCapable(int32 width, int32 height);
	virtual	BRect				OverlayOutputFrame(const BRect& where);
	virtual	bool				HasOverlayPlane(const BRect& where);
	virtual	status_t			GetOverlayRestrictions(const Overlay* overlay,
									overlay_restrictions* restrictions);
	virtual	bool				CheckOverlayRestrictions(int32 width,
									int32 height, color_space colorSpace);
	virtual	const overlay_buffer* AllocateOverlayBuffer(int32 width,
									int32 height, color_space space);
	virtual	void				FreeOverlayBuffer(const overlay_buffer* buffer);
	virtual	void				ConfigureOverlay(Overlay* overlay);
	virtual	void				HideOverlay(Overlay* overlay);

			status_t			InitCheck() const;

			// Outputs beside the first one. They show their part of the
			// same render buffer; ScreenManager owns a screen for each.
			void				GetConnectedOutputs(
									std::vector<uint32>& connectors);
			HWInterface*		AddOutput(uint32 connector);
			void				RemoveOutput(uint32 connector);
			// True once after the connector's preferred mode changed.
			bool				TakeOutputModeChange(uint32 connector);

			// Every connected connector, the first one and the
			// disabled ones included.
			struct OutputInfo {
				uint32	connector;
				// Its place among the device's connectors.
				int32	index;
				BString	name;
				bool	disabled;
				bool	first;
				bool	connected;
			};
			void				ListOutputs(std::vector<OutputInfo>& outputs);
			// A disabled output gets no screen and its CRTC is off. The
			// first one only when another output can take its place.
			void				SetOutputDisabled(uint32 connector,
									bool disabled);

			// The output to take over from a gone or disabled first one, or 0.
			uint32				OutputToPromote();
			// The caller removes the output's own screen.
			bool				PromoteOutput(uint32 connector);
			// The other card's output to carry on at when the first card has
			// none left, or 0.
			uint32				OutputToAdopt();
			bool				AdoptOutput(uint32 connector);
			// The adopted output, or 0.
			uint32				StandIn() const { return fStandIn; }
			// The first output is usable again or the adopted one is gone.
			bool				ReleaseStandIn();
			bool				IsInternalConnector(uint32 connector);
			virtual	bool		IsInternalPanel() const;

			status_t			SetOutputMode(uint32 connector,
									const display_mode& mode);
			status_t			GetOutputMode(uint32 connector,
									display_mode* mode);
			status_t			GetOutputPreferredMode(uint32 connector,
									display_mode* mode);
			status_t			GetOutputModeList(uint32 connector,
									display_mode** _modeList, uint32* _count);
			status_t			GetOutputMonitorInfo(uint32 connector,
									monitor_info* info);
			status_t			GetOutputConnectorName(uint32 connector,
									BString& name);
			BPoint				OutputOrigin(uint32 connector);
			status_t			SetOutputOrigin(uint32 connector,
									BPoint origin);
			int32				OutputOrientation(uint32 connector);
			status_t			SetOutputOrientation(uint32 connector,
									int32 orientation);
			int32				OutputReflection(uint32 connector);
			status_t			SetOutputReflection(uint32 connector,
									int32 reflection);
			uint32				OutputDPMSMode(uint32 connector);
			status_t			SetOutputDPMSMode(uint32 connector,
									uint32 state);

	static	status_t			ProposeModeFromList(display_mode* modeList,
									uint32 count, display_mode* candidate,
									const display_mode* low,
									const display_mode* high);

private:
	struct FlipToken;
	struct Output;
	// A card beside the first one, its outputs in the same desktop.
	struct Card {
		int		slot;
		int		fd;
		int		index;
		int		deviceId;
#ifdef HAVE_GBM
		struct gbm_device*	gbm;
#endif
	};
			void				_BindBacklight();
			void				_BindDdc();
			bool				_LoadOutputSprite(Output* output);
			void				_SyncOutputSprites();
			void				_RefreshOutputSprites();
			BRect				_SpriteFrame(const BPoint& where) const;
			bool				fFirstSpriteParked = false;
			thread_id			fCursorLockThread = -1;
			bool				_FirstUsable();
			uint32				_FirstKey() const;
			void				_SyncStandIn(Output* output);
			int					_FdForKey(uint32 key) const;
			bool				_GammaTarget(int& fd, uint32_t& crtc);
			int					_CardIndexForSlot(int slot) const;
			void				_OpenCards(
									const struct drm_extra_card* extras,
									int count);
			std::vector<Card>	fCards;
	friend class				DrmOverlayPlane;
	friend class				DrmScanout;

	static	int32				_EventThreadEntry(void* data);
			void				_EventThreadMain();
			void				_RestoreDisplay();
			void				_RepaintAfterDPMS();
			status_t			_WriteDPMS(uint32 state);
			bool				_SetDPMSAtomic(uint32 state);
			void				_QuiesceForDPMS(uint32 state,
									std::vector<std::pair<uint32, uint32> >*
									savedOutputs);
			void				_RestoreAfterDPMSFailure(uint32 previous,
									const std::vector<std::pair<uint32,
										uint32> >& savedOutputs);
			void				_HandleHotplug();
			bool				_RescanConnectors();
			bool				_CheckResume();
			void				_OnResume();
			void				_DrainPendingFlip();
			void				_ScheduleResize();
	static	int32				_ResizeThreadEntry(void* data);
			void				_ApplyResize();
			status_t			_GetPreferredMode(display_mode* mode,
									bool probe);
	static	void				_FillModeInfo(display_mode& mode,
									const drmModeModeInfo& m);

	static	void				_PageFlipHandler(int fd, unsigned int frame,
									unsigned int sec, unsigned int usec,
									void* data);
			// Front/back swap, flip event or paced flip.
			// Entered with fFlipMutex held; releases it.
			void				_FinishFrameSwap();
			// Fallback for drivers whose page flip never works: wait a
			// vblank, drmModeSetCrtc the back fb, then swap as a flip
			// completion would. Tearing possible, display usable.
			bool				_VblankPacedFlip();

			void				_SelectPresentMode();
			void				_DamageAll();
			void				_Wake();
			// Event thread, exclusive lock held: brings fWriteTarget up
			// to the render buffer over region.
			void				_ComposeFrame(const BRegion& region);
			void				_TraceMissedRefresh(uint32 output, unsigned frame,
										bigtime_t when, bigtime_t period);
			status_t			_DirtyFlush(uint32_t fb_id,
									const BRegion& damage);
			// Logical damage as physical clips inside the framebuffer.
			uint32				_DamageClips(const BRegion& damage,
										drm_mode_rect* clips, uint32 max) const;
	static	uint32				_DamageClips(const BRegion& damage,
										drm_mode_rect* clips, uint32 max,
										int32 logicalW, int32 logicalH,
										int32 orientation, int32 reflection);

			// Direct render: the painter draws into the scanout buffers
			// and the flip completion copies only the region the recycled
			// target is missing. Opt-in with VOS_DRM_DIRECT_RENDER=1.
			void				_SetupDirectRender();
			void				_LeaveDirectRender();
			int32				_AgeSlotForFb(uint32_t fbId) const;
			void				_DirectFlipComplete();
			bigtime_t			_FramePeriod() const;
	static	bigtime_t			_FramePeriodFor(const display_mode& mode);

			void				_BlitRect(RenderingBuffer* src,
									RenderingBuffer* dst,
									const BRect& frame);
			void				_BlitRect(RenderingBuffer* src,
									RenderingBuffer* dst,
									const BRect& frame, int32 orientation,
									int32 reflection);

			// srcBg and area are the output's own; origin is where the
			// output sits on the desktop.
			void				_BlendCursor(RenderingBuffer* srcBg,
									RenderingBuffer* dst, IntRect area,
									const BPoint& origin, int32 orientation,
									int32 reflection) const;
			// The cursor's desktop frame even when a sprite shows it.
			IntRect				_SoftCursorFrame() const;

			// The first output and the others.
			struct modeset_dev*	_PickDev() const;
			BRect				_Frame() const;
			BRect				_DesktopBounds() const;
			bool				_SingleOutput() const;
			void				_RepackLayout();
			void				_RebuildRenderBuffer(uint32 width,
									uint32 height);
			void				_AddDamage(const BRect& frame);
			void				_AddDamage(const BRegion& region);
			void				_AddOutputDamage(const BRect& frame);
			// fDirtyMutex held.
			void				_SplitDamage(const BRect& frame,
									bool outputsOnly);
			void				_DamageOutputs();
			// Unexpired holds, screen coordinates; fDirtyMutex held.
			void				_Publish(const BRect& frame);
			void				_ReportHoldStats();
	virtual	void				WakePublisher()	{ _Wake(); }
			Output*				_FindOutput(uint32 connector) const;
			status_t			_SetupOutput(Output* output);
			void				_TeardownOutput(Output* output);
			bool				_OutputsWaiting();
			void				_PresentOutputs();
			void				_OutputFlipComplete(uint32 connector,
									uint64_t generation);
			void				_RestoreOutputs(bool onlyLost = false);
			void				_SetOutputDPMS(Output* output, uint32 state);

			status_t			_ModeListFor(uint32 connector,
									int32 orientation,
									display_mode** _modeList, uint32* _count);
			status_t			_PreferredModeFor(uint32 connector,
									int32 orientation, bool probe,
									display_mode* mode);
			status_t			_MonitorInfoFor(uint32 connector,
									monitor_info* info);
			status_t			_EdidInfoFor(uint32 connector,
									monitor_info* info);
			status_t			_ConnectorNameFor(uint32 connector,
									BString& name);

		virtual	void				_CopyToFront(uint8* src, uint32 srcBPR,
									int32 x, int32 y,
									int32 right, int32 bottom) const;


#if defined(__x86_64__) || defined(__i386__)
	static	void				_BlitRect_AVX2(const uint8* s, uint8* d,
									uint32 srcBpr, uint32 dstBpr,
									int32 bytes, int32 rows);
#endif

			int					_CrtcIndex(uint32_t crtc_id);
			void				_ProbeAtomic();
			void				_ProbeCursor();
			void				_Repaint();
			int					_ApplyCursorPlane(uint32_t fb_id, int32 x,
									int32 y);
			void				_DisableHardwareCursor();
			void				_DiscoverProperties();
			void				_DiscoverPlaneProps(int fd,
									uint32_t plane_id, PlaneProps& props);
			void				_DiscoverCrtcProps(uint32_t crtc_id);
			void				_DiscoverConnProps(uint32_t conn_id);
			void				_DiscoverPanelOrientation();
			void				_DiscoverPanelReflection();
			bool				_ApplyDmiOrientationQuirk(uint32_t width,
									uint32_t height);
			void				_ApplyOrientationSwap(uint32_t w, uint32_t h,
									uint32_t& outW, uint32_t& outH) const;
			// False when rotated or when we own no cursor plane.
			// VOS_HW_CURSOR forces the legacy sprite on for testing.
			bool				_HardwareCursorUsable() const;

			status_t			_AtomicModeset(uint32_t fb_id,
									drmModeModeInfo* mode);
			// One request: primary fb (+damage clips) and cursor plane.
			status_t			_AtomicCommitFrame(uint32_t fb_id,
								const BRegion* damage,
								const CursorUpdate* cursor,
								const std::vector<PlaneUpdate>* planes,
								FlipToken* token);
			status_t			_AtomicSetCursor(uint32_t fb_id,
									uint32_t crtc_id,
									int32 x, int32 y,
									uint32_t w, uint32_t h,
									bool testOnly = false);

			static int			fFd;

			DrmBuffer*			fFrontBuffer;
			DrmBuffer*			fBackBuffer;
			DrmBuffer*			fWriteTarget;

			display_mode		fDisplayMode;

			struct libseat*		fSeat;
			int					fDeviceId;
			std::atomic<bool>	fSessionActive;

			std::atomic<bool>	fInitialized;
			std::atomic<bool>	fRunning;

			thread_id			fEventThread;
			thread_id			fResizeThread;
			std::atomic<bool>	fResizeBusy;
			std::atomic<bool>	fResizePending;
			bigtime_t			fLastModeCheck;
			// Written from SetMode() (app thread) and the event/resize
			// threads; the poll reads them without the mode lock.
			std::atomic<uint32_t>	fLastPreferredWidth;
			std::atomic<uint32_t>	fLastPreferredHeight;
			std::atomic<bool>	fUserSetMode;
			sem_id				fSessionSem;

			struct udev*		fUdev;
			struct udev_monitor* fUdevMonitor;
			int					fUdevFd;
			bigtime_t			fLastSuspendCheck;

#ifdef HAVE_GBM
			// Created on the first GBM buffer request, never at init.
			struct gbm_device*	fGbmDevice;
#endif

			// Spans every output; each one presents its own rectangle.
			MallocBuffer*		fRenderBuffer;
			// What the outputs compose from: the drawing threads copy
			// finished regions here from fRenderBuffer under parallel
			// access, which the compose excludes.
			MallocBuffer*		fPublished;
			// The first output: connector, place, part of the buffer.
			struct modeset_dev*	fDev;
			BPoint				fOrigin;
			DrmBufferView		fSource;
			DrmBufferView		fPubSource;
			// Changed under the exclusive lock and fDirtyMutex; read
			// under either.
			std::vector<Output*>	fOutputs;
			// fDirtyMutex.
			std::vector<uint32>	fDisabledOutputs;
			// Connectors that found no CRTC, for the one log line.
			std::vector<uint32>	fSkippedOutputs;
			// The output standing in for the parked first one; the
			// exclusive lock.
			uint32				fStandIn = 0;

			// Written only under fFlipMutex (SetMode, _OnSessionEnable),
			// read lock-free by the event thread's flip gate; atomic so
			// the unlocked read is well-defined. The buffer pointers it
			// gates are validated under fFlipMutex before use.
			std::atomic<bool>	fPageFlipEnabled;
			std::atomic<bool>	fPageFlipPending;
			// When the last cursor-only commit was issued; 0 once its
			// event arrived. Stale after a few frames.
			std::atomic<bigtime_t>	fCursorInFlightAt;

			// Serializes buffer pointer swaps (page-flip completion) against
			// the SetMode() teardown that deletes those same buffers, and
			// guards fDisplayMode's virtual size while a flip blits. Never
			// held across a LockExclusiveAccess: the flip handler runs on
			// the event thread and must not block on the mode lock, which
			// SetMode() holds while it waits for that very handler.
			pthread_mutex_t		fFlipMutex;
			// Bumped whenever buffers are torn down or a drain gives up on
			// an in-flight flip; a completion event whose token generation
			// no longer matches is stale and must not swap anything.
			uint64_t			fFlipGeneration;
			// One heap token per issued flip, freed by the completion
			// handler. A token for an abandoned flip stays listed so the
			// eventual late event can be recognised and dropped, and the
			// destructor reaps any the kernel never delivered.
			struct FlipToken {
				DrmHWInterface*	hw;
				uint64_t		generation;
				// Connector of the output flipped; 0 is the first one.
				uint32_t		output;
				// A cursor-only commit: no frame to swap.
				bool			cursorOnly;
				// Plane updates riding this flip.
				std::vector<PlaneNote> planes;
				// Shows a client buffer, named by scanoutSerial, or the
				// composed layers, named by layers.
				bool			scanout;
				uint64_t		scanoutSerial;
				std::vector<LayerNote> layers;
			};
			std::vector<FlipToken*> fFlipTokens;
			pthread_cond_t		fFlipCond;
			// Guards the modeset_dev list against udev hotplug/rescan while
			// the event thread's flip path and the cursor ioctls hold a
			// pointer into it. Copy scalars under this lock; the long users
			// (SetMode, resize) are already serialized by the mode lock.
			pthread_mutex_t		fModesetMutex;

			// fAccumulatedDirty collects damage until the event thread
			// composes a frame. fBackStale is what fWriteTarget still
			// misses: the damage of the frame composed while it was on
			// screen. Each buffer is brought up to date only when it is
			// about to be shown.
			BRegion				fAccumulatedDirty;
			BRegion				fBackStale;
			bool				fHoldStats;
			bigtime_t			fHoldStatsAt;
			bool				fNeedsFlip;
			BFutexLocker		fDirtyMutex;

			// One scanout buffer flushed by damage, for drivers that
			// upload on commit: they ignore damage clips across a
			// framebuffer change, so every flip would upload the screen.
			bool				fDamageFlush;
			// A wake is already in the eventfd; saves a write per draw.
			std::atomic<bool>	fWakeQueued;

			// Serialises _BlendCursor's writes to the scanout buffer when
			// several threads present under the parallel lock (no flip).
			mutable pthread_mutex_t	fCursorBlendMutex;

			// Direct render state. fAgeTracker and the slot map are only
			// touched under the exclusive lock. The pacing lock is the
			// event thread's exclusive lock, held from flip issue to
			// completion so no painter writes the scanned buffer.
			BufferAgeTracker	fAgeTracker;
			std::atomic<bool>	fDirectRender;
			int64				fFrameSerial;
			uint32_t			fAgeFbIds[2];
			int32				fAgeSlotCount;
			bool				fPacingLockHeld;
			bigtime_t			fFlipIssueTime;
			bigtime_t			fLastFlipIssue;
			std::atomic<bigtime_t>	fLastFlipDone;
			// Completions arrive on a real vblank, so no issue pacing.
			bool				fFlipVblank;

			int					fWakeFd;

			// Written by SetDPMSMode() on an app thread, read by the event
			// thread's flip gate; atomic so the flip path can check it
			// under fFlipMutex without the connector lock.
			std::atomic<uint32>	fDpmsState;

			struct backlight*	fBacklight;
			DdcCi				fDdc;

			float				fTemperature;
			// Cleared when gamma_size is 0 or drmModeCrtcSetGamma fails.
			bool				fTemperatureSupported;

			bool				fAtomicSupported;
			bool				fNvidiaDrm;
			uint32_t			fPrimaryPlaneId;
			uint32_t			fCursorPlaneId;
			// Which API armed the cursor plane; set once by _ProbeCursor().
			bool				fCursorUsesAtomic;
			// Flip, cursor, planes and damage ride one atomic
			// request (VOS_ATOMIC_BATCH=0 keeps the legacy ioctls).
			bool				fAtomicBatch;
			CursorUpdate		fStagedCursor;
			// Overlay plane changes for the next frame commit (fDirtyMutex).
			std::vector<PlaneUpdate>	fStagedPlanes;
			// False when the caller must apply the update itself.
			bool				_StagePlane(const PlaneUpdate& update);
			// Reports staged updates to the listeners of their planes.
			void				_NotifyPlanes(
									const std::vector<PlaneNote>& notes,
									bool shown, bigtime_t when);
			void				_DropStagedPlane(uint32_t output,
									uint32_t planeId);
			void				_SetPlaneNow(const PlaneUpdate& update);
		// Armed once unsupported flip errors reach the limit: the
		// driver has dumb buffers but no working page flip. Cleared
		// on session enable; only flip-unsupported errnos count.
		bool				fVblankPacedFlip;
		uint32_t			fFlipFailures;
		bool				fFlipRecovered;
		bigtime_t			fCursorRetryAt;
		bigtime_t			fCursorBackoff;
		// Set while a modeset is in flight; a flip EINVAL during a
		// modeset is transient, not proof the flip is broken.
		std::atomic<bool>	fModesetActive;
			uint32_t			fModeBlobId;
			struct PlaneProps	fPlaneProps;
			struct PlaneProps	fCursorPlaneProps;
			struct CrtcProps	fCrtcProps;
			struct ConnProps	fConnProps;

			// Overlay planes: discovery list, claim state, and the
			// legacy channel/buffer shims Overlay goes through.
			std::vector<OverlayPlaneInfo>	fOverlayPlanes;
			pthread_mutex_t		fOverlayMutex;
			// Listener callbacks run with no lock held; the count lets
			// WaitOverlayNotifications() wait for the ones in flight.
			pthread_mutex_t		fNotifyMutex;
			pthread_cond_t		fNotifyCond;
			int32				fNotifying;
			pthread_mutex_t		fGbmMutex;
			int32				fOverlayChannelCounter;
			std::vector<overlay_token>	fOverlayChannels;
			struct DrmOverlayBuffer {
				overlay_buffer	buffer;
				DrmOverlayPlane*	plane;
			};
			std::vector<DrmOverlayBuffer*>	fOverlayBuffers;

			status_t			_ClaimOverlayPlane(uint32 width, uint32 height,
									uint32 fourcc, uint32 bpp,
									color_space space, int dmabufFd,
									uint32 stride, uint32 sharedHandle,
									OverlayPlane** _plane, uint32 output = 0,
									int sharedFd = -1, uint64 modifier = 0);
			void				_BackOffCursor();
			void				_NoteCursorBusy(int err);
			bool				_CommitInFlight();
			bool				_CommitCursorOnly(const CursorUpdate& update);
			void				_ResetFlipState();
			void				_RearmOverlayPlanes();
			void				_RearmCursor();
			// Claims go back; with dropInfo the planes are forgotten too.
			// kAllOutputs is every output.
			void				_ReleaseOverlayPlanes(
									uint32 output = kAllOutputs,
									bool dropInfo = true);
			void				_DiscoverOutputPlanes(Output* output);
			// The output wholly holding where; false when none does.
			bool				_OutputFor(const BRect& where, uint32* output,
									BRect* frame);
			bool				_PlaneTarget(uint32 output, int* fd,
									uint32_t* crtc, BPoint* origin);
	static	const uint32		kAllOutputs = 0xffffffff;
			// Whether the plane takes the format with the modifier; a
			// plane without IN_FORMATS takes any listed format as linear.
	static	bool				_PlaneAccepts(const OverlayPlaneInfo& info,
									uint32 format, uint64 modifier);
			OverlayPlaneInfo*	_FindOverlayPlaneInfo(uint32_t output,
									uint32_t planeId);
			DrmOverlayBuffer*	_FindOverlayBuffer(const overlay_buffer* buffer);

			// Primary plane of the first output, for scanout buffers.
			std::vector<PlaneFormat>	fPrimaryFormats;

			// Direct scanout of a client buffer on the first output;
			// fDirtyMutex guards it. The fb to show next is staged
			// until the event thread flips it.
			DrmScanout*			fScanout;
			uint32_t			fScanoutFb;
			uint64_t			fScanoutSerial;
			bool				fScanoutOnScreen;
			// Framebuffers of released scanouts, removed once the desktop
			// is on screen again.
			std::vector<DrmScanout::Buffer>	fScanoutZombies;
			status_t			_ScanoutShow(DrmScanout* scanout,
									uint32_t fbId, uint64_t serial,
									const BRect* destination = NULL);
			// A layer moved or shows another part; fDirtyMutex held by
			// neither.
			void				_LayerChanged(DrmScanout* scanout,
									const BRect& oldDest,
									const BRegion& oldVisible);
			status_t			_ScanoutMove(DrmScanout* scanout,
									const BRect* destination,
									const BRegion* visible);
			bool				_IsLayer(const DrmScanout* scanout) const;
			status_t			_TestScanoutFb(uint32_t fbId, int32 width,
									int32 height);
			status_t			_AcquireDirect(ServerBitmap* bitmap,
									OverlayPlane** _plane,
									const BRect& destination);
			// The GPU draws the desktop and the client buffers of every
			// layer into the frame, on the display GPU of the first output.
			status_t			_AcquireCompose(ServerBitmap* bitmap,
									OverlayPlane** _plane,
									const BRect& destination,
									const BRegion& visible);
			bool				_ComposeAllowed();
			// Event thread, exclusive lock held; a SwapChainCompose result.
			int					_ComposeSurface(
									const std::vector<ComposeDraw>& layers,
									const BRegion& damage, uint32_t* _fb);
			// The composed scanouts, bottom to top; fDirtyMutex guards the
			// list. Never together with fScanout.
			std::vector<DrmScanout*> fLayers;
			// A layer changed since the frame that drew it; fDirtyMutex.
			bool				fLayersStale;
			SwapChainCompose*	fCompose;
			// Set when a composed scanout goes; the buffers follow once
			// the desktop is on screen.
			std::atomic<bool>	fComposeTrim;
			void				_ScanoutDetach(DrmScanout* only, bool notify);
			void				_CheckScanout();
			void				_FlushScanoutZombies();
			void				_NotifyLost(const std::vector<
									OverlayPlaneListener*>& listeners);
			void				_NotifyBegin(int32 count);
			void				_NotifyEnd(int32 count);
			void				_NotifyScanout(uint64_t serial, bool shown,
									bigtime_t when);
			void				_NotifyLayers(
									const std::vector<LayerNote>& notes,
									bool shown, bigtime_t when);
			bool				_PrimaryAccepts(uint32 format,
									uint64 modifier) const;

			bool				fVRRSupported;
			bool				fVRREnabled;
			// The setting or VOS_VRR; enabled needs the property too.
			bool				fVRRWanted;
			void				_ApplyVRR();

			// Elaborated as "enum PanelOrientation": the PanelOrientation()
			// accessor above hides the bare type name inside this class.
			// What the scanout applies: fMountingOrientation composed with
			// fUserOrientation. Every present path rotates by this.
			enum PanelOrientation
								fPanelOrientation;
			// How the panel sits in the device (kernel property, DMI quirk,
			// VOS_PANEL_ORIENTATION), and the user's rotation relative to it.
			int32				fMountingOrientation;
			int32				fUserOrientation;
			// B_PANEL_REFLECTION_* from PanelOrientationTransform.h.
			int32				fPanelReflection;
};

#endif
