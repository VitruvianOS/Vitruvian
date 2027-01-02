find_package(Freetype REQUIRED)

find_library(DRM_LIBRARY NAMES drm)
find_path(DRM_INCLUDE_DIR NAMES libdrm/drm.h)

# TODO would be cool if DeclareDependency in deps.cmake accepted
# a parameter that will use PkgConfig automatically when available
find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBSEAT REQUIRED IMPORTED_TARGET libseat)
pkg_check_modules(LIBEVDEV REQUIRED IMPORTED_TARGET libevdev)
pkg_check_modules(GBM gbm)
add_definitions(-DFONTCONFIG_ENABLED)

if(GBM_FOUND)
	add_definitions(-DHAVE_GBM)
	# The swap chain GPU copy.
	pkg_check_modules(GPUCOPY REQUIRED egl glesv2)
endif()

# 2.4.97 is the committed floor: the last libdrm symbol the DRM backend
# plans to need lands there. Below it, or on a builder with old kernel
# headers, the HAVE_DRM_* guards turn the affected paths off and
# app_server still builds, legacy-only.
pkg_check_modules(LIBDRM libdrm>=2.4.97)
if(NOT LIBDRM_FOUND)
	message(STATUS "libdrm older than 2.4.97: DRM backend builds "
		"legacy-only via the HAVE_DRM_* guards")
endif()

include(CheckSymbolExists)
set(CMAKE_REQUIRED_INCLUDES ${DRM_INCLUDE_DIR} ${DRM_INCLUDE_DIR}/libdrm)
# The probes link, so the library has to be on their link line too.
set(CMAKE_REQUIRED_LIBRARIES ${DRM_LIBRARY})
check_symbol_exists(drmModeAtomicCommit "xf86drmMode.h" HAVE_DRM_ATOMIC)
check_symbol_exists(drmModeCreateLease "xf86drmMode.h" HAVE_DRM_LEASE)
check_symbol_exists(drmModeFormatModifierBlobIterNext "xf86drmMode.h"
	HAVE_DRM_FMTMOD_ITER)
check_symbol_exists(drmModeAddFB2WithModifiers "xf86drmMode.h"
	HAVE_DRM_ADDFB2_MODS)
unset(CMAKE_REQUIRED_LIBRARIES)

if(HAVE_DRM_ATOMIC)
	add_definitions(-DHAVE_DRM_ATOMIC)
endif()
if(HAVE_DRM_LEASE)
	add_definitions(-DHAVE_DRM_LEASE)
endif()
if(HAVE_DRM_FMTMOD_ITER)
	add_definitions(-DHAVE_DRM_FMTMOD_ITER)
endif()
if(HAVE_DRM_ADDFB2_MODS)
	add_definitions(-DHAVE_DRM_ADDFB2_MODS)
endif()


Server(
	app_server

	SOURCES
		Angle.cpp
		AppServer.cpp
		BitmapManager.cpp
		Canvas.cpp
		ClientMemoryAllocator.cpp
		CursorData.cpp
		CursorManager.cpp
		CursorSet.cpp
		DelayedMessage.cpp
		Desktop.cpp
		DesktopListener.cpp
		DesktopSettings.cpp
		DirectWindowInfo.cpp
		DisplayChangeTracker.cpp
		DrawState.cpp
		EventDispatcher.cpp
		PortWaiter.cpp
		PowerManager.cpp
		EventStream.cpp
		InputManager.cpp
		IntPoint.cpp
		IntRect.cpp
		Layer.cpp
		MessageLooper.cpp
		OffscreenServerWindow.cpp
		OffscreenWindow.cpp
		OutputAddonManager.cpp
		PictureBoundingBoxPlayer.cpp
		ProfileMessageSupport.cpp
		RGBColor.cpp
		RegionPool.cpp
		Screen.cpp
		ScreenConfigurations.cpp
		ScreenManager.cpp
		ScreenRelayout.cpp
		ServerApp.cpp
		ServerBitmap.cpp
		ServerCursor.cpp
		ServerFont.cpp
		ServerPicture.cpp
		ServerWindow.cpp
		SystemPalette.cpp
		View.cpp
		BufferAllocator.cpp
		SwapChainGpuCopy.cpp
		ViewSwapChain.cpp
		VirtualOutput.cpp
		VirtualScreen.cpp
		Window.cpp
		WindowList.cpp
		../../kits/shared/PointerControlCore.cpp
		Workspace.cpp
		WorkspacesView.cpp

		decorator/Decorator.cpp
		decorator/DecorManager.cpp
		decorator/DefaultDecorator.cpp
		decorator/DefaultWindowBehaviour.cpp
		decorator/MagneticBorder.cpp
		decorator/TabDecorator.cpp
		decorator/WindowBehaviour.cpp

		font/AppFontManager.cpp
		font/FontCache.cpp
		font/FontCacheEntry.cpp
		font/FontEngine.cpp
		font/FontFamily.cpp
		font/FontManager.cpp
		font/FontStyle.cpp
		font/GlobalFontManager.cpp

		# TODO this should be
		#libasdrawing.a
		drawing/AlphaMask.cpp
		drawing/AlphaMaskCache.cpp
		drawing/BitmapBuffer.cpp
		drawing/BitmapDrawingEngine.cpp
		drawing/drawing_support.cpp
		drawing/DrawingEngine.cpp
		drawing/MallocBuffer.cpp
		drawing/PatternHandler.cpp
		drawing/Overlay.cpp
		drawing/BitmapHWInterface.cpp
		drawing/BBitmapBuffer.cpp
		drawing/DisplayProfile.cpp
		drawing/HWInterface.cpp

		drawing/Painter/GlobalSubpixelSettings.cpp
		drawing/Painter/Painter.cpp
		drawing/Painter/Transformable.cpp
		# drawing_modes
		drawing/Painter/drawing_modes/PixelFormat.cpp
		# bitmap_painter
		drawing/Painter/bitmap_painter/BitmapPainter.cpp
		drawing/Painter/AGGTextRenderer.cpp

		#drawing/interface/remote/NetReceiver.cpp
		#drawing/interface/remote/NetSender.cpp
		#drawing/interface/remote/RemoteDrawingEngine.cpp
		#drawing/interface/remote/RemoteEventStream.cpp
		#drawing/interface/remote/RemoteHWInterface.cpp
		#drawing/interface/remote/RemoteMessage.cpp
		#drawing/interface/remote/StreamingRingBuffer.cpp

		#drawing/interface/local/AccelerantBuffer.cpp
		#drawing/interface/local/AccelerantHWInterface.cpp

		drawing/interface/linux/drm/DrmHWInterface.cpp
		drawing/interface/linux/drm/DrmBuffer.cpp
		drawing/interface/linux/drm/DrmOutput.cpp
		drawing/interface/linux/drm/DdcCi.cpp
		drawing/interface/linux/drm/BufferAgeTracker.cpp
		drawing/interface/linux/drm/modeset.c

		drawing/interface/linux/fbdev/FBDevHWInterface.cpp
		drawing/interface/linux/fbdev/FBDevBuffer.cpp
		#drawing/interface/linux/fbdev/TTy.cpp

		#drawing/interface/linux/LibInputEventStream.cpp
		# LibEvdevEventStream: fallback event stream (hardcoded US
		# scancode table, no xkbcommon). Dormant unless the caller
		# sets APP_SERVER_EMBED_INPUT=1 at spawn time — the default
		# input path is input_server, run pre-auth via janus.
		drawing/interface/linux/LibEvdevEventStream.cpp

		stackandtile/SATDecorator.cpp
		stackandtile/SATGroup.cpp
		stackandtile/SATWindow.cpp
		stackandtile/StackAndTile.cpp
		stackandtile/Stacking.cpp
		stackandtile/Tiling.cpp

	LIBS localestub shared agg icon linprog systemd ${FREETYPE_LIBRARY}
		${UDEV_LIBRARIES} ${DRM_LIBRARIES} ${SEAT_LIBRARIES}
		${LIBEVDEV_LIBRARIES} ${GBM_LIBRARIES} ${GPUCOPY_LIBRARIES} ${FONTCONFIG_LIBRARIES} backlight

	RDEF app_server.rdef

	INCLUDES
	${DRM_INCLUDE_DIR}/libdrm/
	${FREETYPE_INCLUDE_DIRS}
	${LIBEVDEV_INCLUDE_DIRS}
	${GBM_INCLUDE_DIRS}
	${GPUCOPY_INCLUDE_DIRS}
	${FONTCONFIG_INCLUDES}
	"${PROJECT_SOURCE_DIR}/src/libs/backlight/"
	"./drawing"
	"./drawing/interface/linux"
	"./drawing/interface/linux/drm"
	"./drawing/interface/linux/fbdev"
	"./drawing/interface/local"
	"./drawing/interface/remote"
	"./font"
	"./stackandtile"
	"./decorator"
	"./drawing/Painter"
	"./drawing/Painter/drawing_modes"
)

UsePrivateHeaders(app_server app interface graphics graphics/common input kernel support system)

# Decorator add-ons subclass app_server classes and resolve them here.
set_target_properties(app_server PROPERTIES ENABLE_EXPORTS ON)

#TODO: we want a custom target_include_directories that does that:
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -iquote ${PROJECT_SOURCE_DIR}/src/servers/app/")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -iquote ${PROJECT_SOURCE_DIR}/src/servers/app/ \
	-iquote ${PROJECT_SOURCE_DIR}/src/servers/app/drawing/Painter/bitmap_painter/ \
	-iquote ${PROJECT_SOURCE_DIR}/src/add-ons/input_server/devices/keyboard/")
