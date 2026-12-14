/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 */

#include "CameraWindow.h"

#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <Application.h>
#include <Autolock.h>
#include <Bitmap.h>
#include <Button.h>
#include <Catalog.h>
#include <CheckBox.h>
#include <Directory.h>
#include <Entry.h>
#include <FindDirectory.h>
#include <GroupLayout.h>
#include <LayoutBuilder.h>
#include <LayoutItem.h>
#include <MenuField.h>
#include <MenuItem.h>
#include <MessageRunner.h>
#include <PopUpMenu.h>
#include <Roster.h>
#include <Size.h>
#include <Slider.h>
#include <StringView.h>
#include <View.h>

#include <media2/FilterCatalog.h>
#include <media2/MediaGraph.h>
#include <media2/MediaRecorder.h>
#include <media2/PlaySound.h>
#include <media2/MediaFilter.h>

#include <algorithm>
#include <math.h>

#include "CameraApp.h"
#include "CameraView.h"
#include "PhotoWriter.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "CameraWindow"


static const uint32 kMsgModeChanged = 'MODE';
static const uint32 kMsgCameraChanged = 'CAMS';
static const uint32 kMsgResChanged = 'RESS';
static const uint32 kMsgFilterChanged = 'FILT';
static const uint32 kMsgMicChanged = 'MICS';
static const uint32 kMsgShutter = 'SHUT';
static const uint32 kMsgZoomChanged = 'ZOOM';
static const uint32 kMsgFilterParamChanged = 'FLPC';
static const uint32 kMsgThumbClicked = 'THMB';
static const uint32 kMsgRecordTick = 'TICK';
static const uint32 kMsgCaptureNow = 'CAPN';
static const uint32 kMsgBurstStep = 'BURS';

// Offered when the device can't list its modes.
static const camera_mode kFallbackModes[] = {
	{ 320, 240, 30.0f },
	{ 640, 480, 30.0f },
	{ 1280, 720, 30.0f },
	{ 1920, 1080, 30.0f }
};

// A device that ignores the requested size is followed at most this often.
static const int32 kMaxReopens = 2;

// Filter parameters arrive as float ranges; sliders work in thousandths
// of the range so fractional values keep their precision.
static const float kFilterParamScale = 1000.0f;


static BMediaFormat
_RawVideoFormat(uint32 width, uint32 height, float rate)
{
	BMediaFormat format;
	format.SetToDefault();
	format.format.type = B_MEDIA_RAW_VIDEO;
	media_raw_video_format& raw = format.format.u.raw_video;
	raw.field_rate = rate;
	raw.width = width;
	raw.height = height;
	raw.color_space = B_RGB32;
	return format;
}


static BMediaFormat
_RawAudioFormat()
{
	BMediaFormat format;
	format.SetToDefault();
	format.format.type = B_MEDIA_RAW_AUDIO;
	media_raw_audio_format& raw = format.format.u.raw_audio;
	raw.frame_rate = 48000.0f;
	raw.channel_count = 2;
	raw.format = media_raw_audio_format::B_AUDIO_SHORT;
	raw.byte_order = B_MEDIA_HOST_ENDIAN;
	raw.buffer_size = 4096;
	return format;
}


static BMediaFormat
_Vp8Encoding()
{
	BMediaFormat format;
	format.SetToDefault();
	format.format.type = B_MEDIA_ENCODED_VIDEO;
	format.format.u.encoded_video.encoding = B_CODEC_TYPE_VP8;
	return format;
}


static BMediaFormat
_OpusEncoding()
{
	BMediaFormat format;
	format.SetToDefault();
	format.format.type = B_MEDIA_ENCODED_AUDIO;
	format.format.u.encoded_audio.encoding = B_CODEC_TYPE_OPUS;
	return format;
}


static const char*
_LocationLabel(camera_location location)
{
	switch (location) {
		case B_CAMERA_LOCATION_FRONT:
			return B_TRANSLATE("Front");
		case B_CAMERA_LOCATION_BACK:
			return B_TRANSLATE("Back");
		case B_CAMERA_LOCATION_EXTERNAL:
			return B_TRANSLATE("External");
		default:
			return B_TRANSLATE("Camera");
	}
}


/* static */ void
CameraWindow::_PreviewFrame(void* cookie, bigtime_t /*timestamp*/, void* data,
	size_t size, const BMediaFormat& format)
{
	if (!format.IsRawVideo())
		return;
	((CameraWindow*)cookie)->HandleFrame((const uint8*)data, size,
		format.format.u.raw_video.width, format.format.u.raw_video.height);
}


/* static */ status_t
CameraWindow::_TimerEntry(void* data)
{
	return ((CameraWindow*)data)->_RunTimer();
}


CameraWindow::CameraWindow(BRect frame)
	:
	BWindow(frame, B_TRANSLATE_SYSTEM_NAME("Camera"), B_TITLED_WINDOW,
		B_ASYNCHRONOUS_CONTROLS | B_NOT_ZOOMABLE),
	fView(NULL),
	fStatusLabel(NULL),
	fShutterButton(NULL),
	fThumbButton(NULL),
	fCameraField(NULL),
	fModeField(NULL),
	fResolutionField(NULL),
	fFilterField(NULL),
	fMicField(NULL),
	fModeMenu(NULL),
	fCameraMenu(NULL),
	fResolutionMenu(NULL),
	fFilterMenu(NULL),
	fMicMenu(NULL),
	fZoomSlider(NULL),
	fFilterControlsLayout(NULL),
	fSource(NULL),
	fSplitter(NULL),
	fFilter(NULL),
	fRecorder(NULL),
	fPreview(NULL),
	fFrameLock("camera frames"),
	fLastFrame(NULL),
	fCameras(NULL),
	fCameraIndex(0),
	fCameraStableId(),
	fFilterId("none"),
	fMicId(0),
	fMode(0),
	fTimerDelay(0),
	fReopens(0),
	fTicker(NULL),
	fRecording(false),
	fBurstCancel(false),
	fRecordStart(0),
	fWidth(640),
	fHeight(480),
	fFrameRate(30.0f),
	fHasStoredSize(false),
	fGrid(false),
	fMirrorEnabled(true),
	fQuitRequested(false)
{
	fCameras = new BObjectList<camera_device_info, true>();

	const float kControl = 48;	// touch-sized

	fView = new CameraView(BRect(0, 0, 640, 480), "preview");

	fModeMenu = new BPopUpMenu("mode");
	static const char* const kModeNames[] = { B_TRANSLATE("Photo"),
		B_TRANSLATE("Video"), B_TRANSLATE("Burst"), B_TRANSLATE("Timer 3s"),
		B_TRANSLATE("Timer 10s") };
	for (int32 i = 0; i < 5; i++) {
		BMessage* message = new BMessage(kMsgModeChanged);
		message->AddInt32("index", i);
		fModeMenu->AddItem(new BMenuItem(kModeNames[i], message));
	}
	fModeMenu->SetTargetForItems(this);
	fModeMenu->ItemAt(0)->SetMarked(true);
	fModeField = new BMenuField("mode", B_TRANSLATE("Mode"), fModeMenu);

	fCameraMenu = new BPopUpMenu("camera");
	fCameraField = new BMenuField("camera", B_TRANSLATE("Camera"),
		fCameraMenu);

	fResolutionMenu = new BPopUpMenu("resolution");
	fResolutionField = new BMenuField("res", B_TRANSLATE("Resolution"),
		fResolutionMenu);

	fFilterMenu = new BPopUpMenu("filter");
	fFilterField = new BMenuField("filter", B_TRANSLATE("Filter"), fFilterMenu);

	fMicMenu = new BPopUpMenu("mic");
	fMicField = new BMenuField("mic", B_TRANSLATE("Microphone"), fMicMenu);

	fZoomSlider = new BSlider("zoom", B_TRANSLATE("Zoom"),
		new BMessage(kMsgZoomChanged), 10, 40, B_HORIZONTAL);
	fZoomSlider->SetValue(10);
	// Follow the knob while dragging, not only on release.
	fZoomSlider->SetModificationMessage(new BMessage(kMsgZoomChanged));

	// One control per filter parameter is added here on filter change.
	BView* filterControls = new BView("filter controls", B_WILL_DRAW);
	fFilterControlsLayout = new BGroupLayout(B_VERTICAL, B_USE_SMALL_SPACING);
	filterControls->SetLayout(fFilterControlsLayout);

	fShutterButton = new BButton("shutter", B_TRANSLATE("Capture"),
		new BMessage(kMsgShutter));
	fShutterButton->SetExplicitMinSize(BSize(4 * kControl, kControl));

	fThumbButton = new BButton("thumb", B_TRANSLATE("Last"),
		new BMessage(kMsgThumbClicked));
	fThumbButton->SetExplicitMinSize(BSize(2 * kControl, kControl));
	fThumbButton->SetEnabled(false);

	fStatusLabel = new BStringView("status", B_TRANSLATE("Starting..."));

	fView->SetExplicitMinSize(BSize(320, 240));
	fView->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, B_SIZE_UNLIMITED));

	BGroupLayout* controls = NULL;
	BLayoutBuilder::Group<>(this, B_HORIZONTAL, 0)
		.Add(fView, 3.0f)
		.AddGroup(B_VERTICAL, B_USE_SMALL_SPACING, 1.0f)
			.GetLayout(&controls)
			.SetInsets(B_USE_WINDOW_SPACING)
			.AddGrid(B_USE_SMALL_SPACING, B_USE_SMALL_SPACING)
				.AddMenuField(fCameraField, 0, 0)
				.AddMenuField(fModeField, 0, 1)
				.AddMenuField(fResolutionField, 0, 2)
				.AddMenuField(fFilterField, 0, 3)
				.AddMenuField(fMicField, 0, 4)
			.End()
			.Add(fZoomSlider)
			.Add(filterControls)
			.Add(fStatusLabel)
			.AddGroup(B_HORIZONTAL)
				.Add(fShutterButton, 3.0f)
				.Add(fThumbButton, 2.0f)
			.End()
			.AddGlue()
		.End();
	// Extra width goes to the picture; the controls keep their size.
	controls->SetExplicitMaxSize(
		BSize(controls->PreferredSize().width, B_SIZE_UNLIMITED));

	_BuildGraph();
	_RefreshFilterMenu();
	_LoadSettings();

	// Open at the final size: the mode picked above decides the picture's
	// shape, and the first layout pass must not run at the default frame.
	fView->SetAspect((float)fWidth / fHeight);
	Layout(true);
	_FitToPicture();
}


CameraWindow::~CameraWindow()
{
	delete fTicker;
	delete fSplitter;
	delete fFilter;
	delete fRecorder;
	delete fSource;
	delete fPreview;
	delete fLastFrame;
	delete fCameras;
}


bool
CameraWindow::QuitRequested()
{
	fQuitRequested = true;
	fBurstCancel = true;
	if (fSource != NULL)
		fSource->SetFrameTarget(BMessenger());
	if (fRecording)
		_StopRecording();
	if (fSource != NULL)
		fSource->Stop();
	_DestroyChain();
	_StoreSettings();
	((CameraApp*)be_app)->SaveSettings();
	be_app->PostMessage(B_QUIT_REQUESTED);
	return true;
}


void
CameraWindow::_BuildGraph()
{
	fSource = new BCameraSource("camera");
	fSplitter = new BVideoSplitter();
	fRecorder = new BMediaRecorder("camera-recorder", B_MEDIA_RAW_VIDEO);
	fPreview = new BMediaRecorder("camera-preview", B_MEDIA_RAW_VIDEO);
	fPreview->SetBufferHooks(&CameraWindow::_PreviewFrame, NULL, this);
	fPreview->Start();

	fRecorder->SetFormat(_RawVideoFormat(fWidth, fHeight, fFrameRate));
	fRecorder->SetAudioFormat(_RawAudioFormat());
}


void
CameraWindow::_RebuildChain()
{
	if (fSource == NULL || fSplitter == NULL)
		return;

	_DestroyChain();

	BMediaGraph* graph = BMediaGraph::Instance();
	if (graph == NULL)
		return;

	BMediaOutput* head = fSource->OutputAt(0);
	if (fFilter != NULL && fFilter->InitCheck() == B_OK
		&& graph->Connect(head, fFilter->Input()) == B_OK) {
		head = fFilter->Output();
	}

	graph->Connect(head, fSplitter->Input());

	BMediaOutput* tapOutput = fSplitter->AddOutput();
	if (tapOutput != NULL)
		graph->Connect(tapOutput, fPreview->VideoInput());
}


static void
_Unlink(BMediaGraph* graph, BMediaOutput* output)
{
	if (output == NULL || !output->IsConnected())
		return;
	BMediaInput* input = dynamic_cast<BMediaInput*>(output->Binding());
	if (input != NULL)
		graph->Disconnect(output, input);
}


void
CameraWindow::_DestroyChain()
{
	BMediaGraph* graph = BMediaGraph::Instance();
	if (graph == NULL)
		return;

	if (fSource != NULL)
		_Unlink(graph, fSource->OutputAt(0));
	if (fFilter != NULL)
		_Unlink(graph, fFilter->Output());
	if (fSplitter == NULL)
		return;

	while (fSplitter->CountOutputs() > 0) {
		BMediaOutput* output = fSplitter->OutputAt(0);
		if (output == NULL)
			break;
		fSplitter->RemoveOutput(output);
	}
}


void
CameraWindow::HandleFrame(const uint8* bits, size_t size, uint32 width,
	uint32 height)
{
	if (bits == NULL || width == 0 || height == 0 || fQuitRequested)
		return;

	{
		BAutolock _(fFrameLock);
		if (fLastFrame == NULL
			|| (uint32)fLastFrame->Bounds().Width() + 1 != width
			|| (uint32)fLastFrame->Bounds().Height() + 1 != height) {
			delete fLastFrame;
			fLastFrame = new BBitmap(BRect(0, 0, width - 1, height - 1),
				B_RGB32);
			if (fLastFrame == NULL || fLastFrame->InitCheck() != B_OK) {
				delete fLastFrame;
				fLastFrame = NULL;
				return;
			}
		}
		const size_t frameSize = (size_t)fLastFrame->BytesPerRow() * height;
		if (size >= frameSize)
			memcpy(fLastFrame->Bits(), bits, frameSize);
	}

	if (fView != NULL)
		fView->SetFrame(bits, size, width, height);
}


// Frame notifications carry the size the device settled on; follow it so
// the filter and recorder are built for the real frames.
void
CameraWindow::_FrameArrived(BMessage* message)
{
	int32 width = 0;
	int32 height = 0;
	if (fRecording || fReopens >= kMaxReopens
		|| message->FindInt32("width", &width) != B_OK
		|| message->FindInt32("height", &height) != B_OK
		|| width <= 0 || height <= 0) {
		return;
	}
	if ((uint32)width == fWidth && (uint32)height == fHeight)
		return;

	fWidth = (uint32)width;
	fHeight = (uint32)height;
	float rate = 0;
	if (message->FindFloat("field_rate", &rate) == B_OK && rate > 0)
		fFrameRate = rate;
	// The size the device runs at is now the one to keep.
	fHasStoredSize = true;
	fReopens++;
	_OpenCamera(fCameraIndex);
}




void
CameraWindow::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case B_CAMERA_FRAME:
			_FrameArrived(message);
			break;

		case kMsgModeChanged:
		{
			int32 index = 0;
			message->FindInt32("index", &index);
			_SetMode(index);
			break;
		}

		case kMsgCameraChanged:
		{
			int32 index = -1;
			if (message->FindInt32("index", &index) == B_OK && !fRecording) {
				fCameraIndex = index;
				fReopens = 0;
				_OpenCamera(fCameraIndex);
				_StoreSettings();
			}
			break;
		}

		case kMsgResChanged:
		{
			int32 index = -1;
			message->FindInt32("index", &index);
			if (index < 0 || index >= (int32)fModes.size() || fRecording)
				break;
			fWidth = fModes[index].width;
			fHeight = fModes[index].height;
			fFrameRate = fModes[index].frameRate;
			fHasStoredSize = true;
			fReopens = 0;
			_OpenCamera(fCameraIndex);
			_StoreSettings();
			break;
		}

		case kMsgCameraFrameReshaped:
			fView->InvalidateLayout();
			_FitToPicture();
			break;

		case kMsgFilterChanged:
		{
			BString id;
			if (message->FindString("id", &id) == B_OK && !fRecording) {
				fFilterId = id;
				_SetFilter(id.String());
			}
			_StoreSettings();
			break;
		}

		case kMsgMicChanged:
		{
			int32 device = 0;
			message->FindInt32("device", &device);
			if (!fRecording)
				fMicId = (media_client_id)device;
			_StoreSettings();
			break;
		}

		case kMsgShutter:
			_ShutterPressed();
			break;

		case kMsgZoomChanged:
			fView->SetZoom(fZoomSlider->Value() / 10.0f);
			break;

		case kMsgFilterParamChanged:
		{
			if (fFilter == NULL)
				break;
			int32 param = -1;
			if (message->FindInt32("param", &param) != B_OK)
				break;
			float value = 0;
			int32 raw = 0;
			if (message->FindFloat("value", &value) == B_OK) {
				// menu item carries the parameter value itself
			} else if (message->FindInt32("value", &raw) == B_OK) {
				bool scaled = false;
				message->FindBool("scaled", &scaled);
				// sliders post thousandths of the range; checkboxes
				// post B_CONTROL_ON/B_CONTROL_OFF
				value = scaled ? raw / kFilterParamScale
					: (raw != 0 ? 1.0f : 0.0f);
			} else
				break;
			fFilter->SetParameterValue(param, value);
			break;
		}

		case kMsgThumbClicked:
		{
			entry_ref ref;
			if (fLastPath.Path() != NULL
				&& get_ref_for_path(fLastPath.Path(), &ref) == B_OK) {
				be_roster->Launch(&ref);
			}
			break;
		}

		case kMsgRecordTick:
			if (fRecording) {
				char text[64];
				const bigtime_t elapsed = system_time() - fRecordStart;
				snprintf(text, sizeof(text), "REC %02lld:%02lld",
					(long long)(elapsed / 60000000LL),
					(long long)((elapsed / 1000000LL) % 60));
				fStatusLabel->SetText(text);
			}
			break;

		case kMsgCameraTap:
		{
			// Tap-to-focus: toggling autofocus makes the device search
			// again, and exposure follows in auto mode.
			if (fSource == NULL)
				break;
			if (fSource->ControlSupported(B_CAMERA_PARAM_FOCUS_AUTO) != B_OK) {
				fStatusLabel->SetText(B_TRANSLATE("Focus not supported"));
				break;
			}
			fSource->SetControl(B_CAMERA_PARAM_FOCUS_AUTO, 0.0f);
			fSource->SetControl(B_CAMERA_PARAM_FOCUS_AUTO, 1.0f);
			if (fSource->ControlSupported(B_CAMERA_PARAM_EXPOSURE_AUTO)
					== B_OK) {
				fSource->SetControl(B_CAMERA_PARAM_EXPOSURE_AUTO, 1.0f);
			}
			fStatusLabel->SetText(B_TRANSLATE("Focusing..."));
			break;
		}

		case kMsgCaptureNow:
			_CapturePhoto();
			break;

		case kMsgBurstStep:
		{
			int32 step = 0;
			message->FindInt32("step", &step);
			_CapturePhoto();
			if (step < 4 && !fBurstCancel && !fQuitRequested) {
				BMessage next(kMsgBurstStep);
				next.AddInt32("step", step + 1);
				PostMessage(&next, this);
			}
			break;
		}

		default:
			BWindow::MessageReceived(message);
			break;
	}
}


void
CameraWindow::_SetMode(int32 mode)
{
	if (fRecording)
		_StopRecording();

	fMode = mode;
	fTimerDelay = 0;
	switch (mode) {
		case 0:
			fShutterButton->SetLabel(B_TRANSLATE("Capture"));
			fStatusLabel->SetText(B_TRANSLATE("Photo"));
			break;
		case 1:
			fShutterButton->SetLabel(B_TRANSLATE("Record"));
			fStatusLabel->SetText(B_TRANSLATE("Video"));
			break;
		case 2:
			fShutterButton->SetLabel(B_TRANSLATE("Burst"));
			fStatusLabel->SetText(B_TRANSLATE("Burst"));
			break;
		case 3:
			fTimerDelay = 3;
			fShutterButton->SetLabel(B_TRANSLATE("Timer 3s"));
			fStatusLabel->SetText(B_TRANSLATE("Timer 3s"));
			break;
		case 4:
			fTimerDelay = 10;
			fShutterButton->SetLabel(B_TRANSLATE("Timer 10s"));
			fStatusLabel->SetText(B_TRANSLATE("Timer 10s"));
			break;
		default:
			break;
	}
	_StoreSettings();
}


void
CameraWindow::_FitToPicture()
{
	// The layout centers the preview in whatever height the window has, so
	// size the window to the picture, down to what the controls need.
	// The mode stands in for the picture: it is all there is before the
	// first frame, and the device settles on it.
	const float aspect = (float)fWidth / fHeight;
	const float viewWidth = fView->Bounds().Width();
	const float viewHeight = (viewWidth + 1) / aspect - 1;
	// A picture shorter than the controls widens the window until its
	// height matches them, so no band is left above or below it.
	const float minHeight = GetLayout()->MinSize().height;
	float width = Bounds().Width();
	if (viewHeight < minHeight) {
		width += (minHeight + 1) * aspect - 1 - viewWidth;
	}
	const float height = std::max(minHeight, viewHeight);
	if (fabs(width - Bounds().Width()) >= 1
		|| fabs(height - Bounds().Height()) >= 1)
		ResizeTo(width, height);
}


void
CameraWindow::_SetFilter(const char* filterId)
{
	const bool wasStarted = fSource != NULL && fSource->IsStarted();
	if (wasStarted)
		fSource->Stop();
	_DestroyChain();

	delete fFilter;
	fFilter = NULL;
	BString label(B_TRANSLATE("None"));

	if (filterId != NULL && strcmp(filterId, "none") != 0) {
		BObjectList<BFilterCatalog::Entry, true> entries;
		if (BFilterCatalog::ListEntries(&entries, "video") == B_OK) {
			for (int32 i = 0; i < entries.CountItems(); i++) {
				BFilterCatalog::Entry* entry = entries.ItemAt(i);
				if (entry->id == filterId) {
					fFilter = BFilterCatalog::CreateVideoUnit(*entry);
					label = entry->name;
					break;
				}
			}
		}
	}

	_RebuildChain();
	if (wasStarted)
		fSource->Start();

	// Filters sit in submenus, so the field cannot take the label from a
	// marked top-level item.
	if (fFilter == NULL)
		label = B_TRANSLATE("None");
	if (fFilterField->MenuItem() != NULL)
		fFilterField->MenuItem()->SetLabel(label.String());

	_ClearFilterControls();
	_BuildFilterControls();
}


// The kit reports each parameter as a name and a float range; the shape
// of the range picks the control: a 0..1 switch reads as a checkbox, a
// short whole-number span as a menu of steps, anything else as a slider.
void
CameraWindow::_BuildFilterControls()
{
	if (fFilter == NULL || fFilterControlsLayout == NULL)
		return;

	const int32 kMaxMenuSteps = 16;

	for (int32 i = 0; i < fFilter->CountParameters(); i++) {
		BString name;
		float min = 0;
		float max = 0;
		float value = 0;
		if (fFilter->GetParameterInfo(i, &name, &min, &max, &value) != B_OK)
			continue;
		if (max < min) {
			float swap = min;
			min = max;
			max = swap;
		}
		if (name.IsEmpty()) {
			name = B_TRANSLATE("Parameter %index%");
			BString index;
			index << i;
			name.ReplaceFirst("%index%", index);
		}

		BMessage* message = new BMessage(kMsgFilterParamChanged);
		message->AddInt32("param", i);

		if (min == 0 && max == 1) {
			BCheckBox* checkBox
				= new BCheckBox(name.String(), name.String(), message);
			checkBox->SetValue(value != 0 ? B_CONTROL_ON : B_CONTROL_OFF);
			fFilterControlsLayout->AddView(checkBox);
			continue;
		}

		const bool whole = min == floorf(min) && max == floorf(max)
			&& value == floorf(value);
		const int32 steps = (int32)(max - min);
		if (whole && steps > 2 && steps <= kMaxMenuSteps) {
			BPopUpMenu* menu = new BPopUpMenu(name.String());
			for (int32 step = 0; step <= steps; step++) {
				const float itemValue = min + step;
				char label[32];
				snprintf(label, sizeof(label), "%d", (int)itemValue);
				BMessage* itemMessage = new BMessage(*message);
				itemMessage->AddFloat("value", itemValue);
				BMenuItem* item = new BMenuItem(label, itemMessage);
				if (itemValue == value)
					item->SetMarked(true);
				menu->AddItem(item);
			}
			menu->SetTargetForItems(this);
			fFilterControlsLayout->AddView(
				new BMenuField(name.String(), NULL, menu));
			delete message;
			continue;
		}

		message->AddBool("scaled", true);
		BSlider* slider = new BSlider(name.String(), name.String(), message,
			(int32)(min * kFilterParamScale),
			(int32)(max * kFilterParamScale), B_HORIZONTAL);
		slider->SetValue((int32)(value * kFilterParamScale));
		// Follow the knob while dragging, not only on release.
		slider->SetModificationMessage(new BMessage(*message));
		fFilterControlsLayout->AddView(slider);
	}
}


void
CameraWindow::_ClearFilterControls()
{
	if (fFilterControlsLayout == NULL)
		return;

	while (fFilterControlsLayout->CountItems() > 0) {
		BLayoutItem* item = fFilterControlsLayout->RemoveItem(0);
		delete item->View();
		delete item;
	}
}


status_t
CameraWindow::_OpenCamera(int32 index)
{
	if (fSource == NULL)
		return B_NO_INIT;

	fSource->Stop();
	_DestroyChain();

	if (fCameras == NULL || index < 0 || index >= fCameras->CountItems()) {
		fStatusLabel->SetText(B_TRANSLATE("No camera found"));
		return B_ENTRY_NOT_FOUND;
	}

	camera_device_info* info = fCameras->ItemAt(index);
	status_t status = fSource->SetToDevice(info->id);
	if (status != B_OK) {
		fStatusLabel->SetText(B_TRANSLATE("Camera unavailable"));
		return status;
	}
	fCameraStableId = fSource->StableId();
	_LoadModes();
	_RefreshResolutionMenu();
	fSource->SetMode(fWidth, fHeight, fFrameRate);
	fSource->SetFrameTarget(BMessenger(this));
	fRecorder->SetFormat(_RawVideoFormat(fWidth, fHeight, fFrameRate));

	_RebuildChain();
	status = fSource->Start();
	if (status != B_OK) {
		fStatusLabel->SetText(B_TRANSLATE("Camera start failed"));
		return status;
	}

	fView->SetMirrored(fMirrorEnabled
		&& fSource->Location() == B_CAMERA_LOCATION_FRONT);
	return B_OK;
}


void
CameraWindow::_RefreshCameraMenu()
{
	while (fCameraMenu->CountItems() > 0)
		delete fCameraMenu->RemoveItem(0);
	fCameras->MakeEmpty();

	BMediaGraph* graph = BMediaGraph::Instance();
	BObjectList<media_client_id, true> clients;
	media_client_id defaultId = 0;
	if (graph != NULL) {
		graph->GetDefaultCamera(&defaultId);
		graph->GetClients(&clients);
	}

	for (int32 i = 0; i < clients.CountItems(); i++) {
		const media_client_id id = *clients.ItemAt(i);
		BMessage info;
		bool isVideo = false;
		if (graph->GetClientInfo(id, &info) != B_OK
			|| info.FindBool("is.video", &isVideo) != B_OK || !isVideo) {
			continue;
		}

		camera_device_info* device = new camera_device_info();
		device->id = id;
		info.FindString("name", &device->name);
		info.FindString("stable_id", &device->stableId);
		device->location = B_CAMERA_LOCATION_UNKNOWN;
		BString location;
		info.FindString("location", &location);
		if (location == "front")
			device->location = B_CAMERA_LOCATION_FRONT;
		else if (location == "back")
			device->location = B_CAMERA_LOCATION_BACK;
		else if (location == "external" || location == "libcamera")
			device->location = B_CAMERA_LOCATION_EXTERNAL;
		device->isDefault = id == defaultId;
		fCameras->AddItem(device);

		BString label(_LocationLabel(device->location));
		if (!device->name.IsEmpty())
			label << ": " << device->name;
		BMessage* message = new BMessage(kMsgCameraChanged);
		message->AddInt32("index", i);
		fCameraMenu->AddItem(new BMenuItem(label.String(), message));
	}

	if (fCameraMenu->CountItems() == 0) {
		fCameraMenu->AddItem(new BMenuItem(B_TRANSLATE("No camera found"),
			NULL));
		fCameraMenu->ItemAt(0)->SetEnabled(false);
	}
	fCameraMenu->SetTargetForItems(this);

	// The remembered camera wins, then the system default.
	fCameraIndex = 0;
	for (int32 i = 0; i < fCameras->CountItems(); i++) {
		camera_device_info* device = fCameras->ItemAt(i);
		if (!fCameraStableId.IsEmpty() && device->stableId == fCameraStableId) {
			fCameraIndex = i;
			break;
		}
		if (fCameraStableId.IsEmpty() && device->isDefault)
			fCameraIndex = i;
	}
	if (fCameraIndex < fCameraMenu->CountItems())
		fCameraMenu->ItemAt(fCameraIndex)->SetMarked(true);
}


void
CameraWindow::_LoadModes()
{
	fModes.clear();
	const bool fromDevice = fSource != NULL
		&& fSource->GetModes(&fModes) == B_OK && !fModes.empty();
	if (!fromDevice) {
		fModes.assign(kFallbackModes, kFallbackModes
			+ sizeof(kFallbackModes) / sizeof(kFallbackModes[0]));
		// Fallback modes only fill the menu, they never pick a size.
		return;
	}

	// Nothing stored: the biggest mode at 30 fps or more, else the
	// fastest. Slower modes stay in the menu.
	if (!fHasStoredSize) {
		size_t best = 0;
		for (size_t i = 1; i < fModes.size(); i++) {
			const camera_mode& m = fModes[i];
			const camera_mode& b = fModes[best];
			const bool mSmooth = m.frameRate >= 29.9f;
			const bool bSmooth = b.frameRate >= 29.9f;
			const int64 mArea = (int64)m.width * m.height;
			const int64 bArea = (int64)b.width * b.height;
			if (mSmooth != bSmooth) {
				if (mSmooth)
					best = i;
			} else if (mSmooth) {
				if (mArea > bArea)
					best = i;
			} else if (m.frameRate > b.frameRate
				|| (m.frameRate == b.frameRate && mArea > bArea))
				best = i;
		}
		fWidth = fModes[best].width;
		fHeight = fModes[best].height;
		fFrameRate = fModes[best].frameRate;
		fHasStoredSize = true;
		return;
	}

	// Keep the chosen size if the device has it, else the closest one with
	// the same shape, so the picture keeps its form factor.
	const double wantedAspect = fHeight > 0 ? (double)fWidth / fHeight : 0;
	const int64 wanted = (int64)fWidth * fHeight;
	size_t best = 0;
	bool bestSameShape = false;
	int64 bestDelta = -1;
	for (size_t i = 0; i < fModes.size(); i++) {
		if (fModes[i].width == fWidth && fModes[i].height == fHeight) {
			fFrameRate = fModes[i].frameRate;
			return;
		}
		const double aspect = (double)fModes[i].width / fModes[i].height;
		const bool sameShape = fabs(aspect - wantedAspect) < 0.01;
		int64 delta = (int64)fModes[i].width * fModes[i].height - wanted;
		if (delta < 0)
			delta = -delta;
		if (bestDelta < 0 || (sameShape && !bestSameShape)
			|| (sameShape == bestSameShape && delta < bestDelta)) {
			bestDelta = delta;
			bestSameShape = sameShape;
			best = i;
		}
	}
	fWidth = fModes[best].width;
	fHeight = fModes[best].height;
	fFrameRate = fModes[best].frameRate;
}


void
CameraWindow::_RefreshResolutionMenu()
{
	while (fResolutionMenu->CountItems() > 0)
		delete fResolutionMenu->RemoveItem(0);

	if (fModes.empty())
		_LoadModes();

	int32 marked = 0;
	for (size_t i = 0; i < fModes.size(); i++) {
		char label[64];
		snprintf(label, sizeof(label), "%ux%u @ %.0f", fModes[i].width,
			fModes[i].height, fModes[i].frameRate);
		BMessage* message = new BMessage(kMsgResChanged);
		message->AddInt32("index", (int32)i);
		fResolutionMenu->AddItem(new BMenuItem(label, message));
		if (fModes[i].width == fWidth && fModes[i].height == fHeight)
			marked = (int32)i;
	}
	fResolutionMenu->SetTargetForItems(this);
	fResolutionMenu->ItemAt(marked)->SetMarked(true);
}


void
CameraWindow::_RefreshFilterMenu()
{
	while (fFilterMenu->CountItems() > 0)
		delete fFilterMenu->RemoveItem(0);

	BMessage noneMessage(kMsgFilterChanged);
	noneMessage.AddString("id", "none");
	fFilterMenu->AddItem(new BMenuItem(B_TRANSLATE("None"),
		new BMessage(noneMessage)));

	BObjectList<BFilterCatalog::Entry, true> entries;
	BFilterCatalog::ListEntries(&entries, "video");
	BPopUpMenu* builtIn = new BPopUpMenu("built-in");
	BPopUpMenu* frei0r = new BPopUpMenu("frei0r");
	for (int32 i = 0; i < entries.CountItems(); i++) {
		BFilterCatalog::Entry* entry = entries.ItemAt(i);
		BMessage message(kMsgFilterChanged);
		message.AddString("id", entry->id);
		BMenuItem* item = new BMenuItem(entry->name.String(),
			new BMessage(message));
		if (entry->group == "frei0r")
			frei0r->AddItem(item);
		else
			builtIn->AddItem(item);
	}
	if (frei0r->CountItems() > 0)
		builtIn->AddItem(new BMenuItem(frei0r));
	else
		delete frei0r;
	builtIn->SetTargetForItems(this);
	fFilterMenu->AddItem(new BMenuItem(builtIn));
	fFilterMenu->ItemAt(0)->SetMarked(true);
	fFilterMenu->SetTargetForItems(this);
}


void
CameraWindow::_RefreshMicMenu()
{
	while (fMicMenu->CountItems() > 0)
		delete fMicMenu->RemoveItem(0);

	BMessage defaultMessage(kMsgMicChanged);
	defaultMessage.AddInt32("device", 0);
	fMicMenu->AddItem(new BMenuItem(B_TRANSLATE("Default"),
		new BMessage(defaultMessage)));

	BObjectList<BMediaGraph::AudioDevice, true> devices;
	BMediaGraph* graph = BMediaGraph::Instance();
	if (graph != NULL)
		graph->GetAudioInputs(&devices);
	for (int32 i = 0; i < devices.CountItems(); i++) {
		BMediaGraph::AudioDevice* device = devices.ItemAt(i);
		BMessage message(kMsgMicChanged);
		message.AddInt32("device", (int32)device->id);
		BMenuItem* item = new BMenuItem(device->name.String(),
			new BMessage(message));
		fMicMenu->AddItem(item);
		if (device->id == fMicId)
			item->SetMarked(true);
	}
	fMicMenu->SetTargetForItems(this);
	if (fMicMenu->FindMarked() == NULL)
		fMicMenu->ItemAt(0)->SetMarked(true);
}


void
CameraWindow::_ShutterPressed()
{
	if (fMode == 1) {
		if (fRecording)
			_StopRecording();
		else
			_StartRecording();
		return;
	}

	if (fMode == 2) {
		fBurstCancel = false;
		BMessage step(kMsgBurstStep);
		step.AddInt32("step", 0);
		PostMessage(&step);
		return;
	}

	if (fTimerDelay > 0) {
		char text[32];
		snprintf(text, sizeof(text), "Timer %d...", (int)fTimerDelay);
		fStatusLabel->SetText(text);
		thread_id id = spawn_thread(&CameraWindow::_TimerEntry,
			"camera-timer", B_NORMAL_PRIORITY, this);
		if (id >= 0)
			resume_thread(id);
		return;
	}

	_CapturePhoto();
}


void
CameraWindow::_CapturePhoto()
{
	BBitmap* frame = NULL;
	{
		BAutolock _(fFrameLock);
		if (fLastFrame != NULL)
			frame = new BBitmap(fLastFrame);
	}

	if (frame == NULL || frame->InitCheck() != B_OK) {
		delete frame;
		fStatusLabel->SetText(B_TRANSLATE("No frame yet"));
		return;
	}

	_PlayShutter();

	BPath userDir;
	if (find_directory(B_USER_DIRECTORY, &userDir, true) != B_OK) {
		delete frame;
		return;
	}
	BString directory(userDir.Path());
	directory << "/Pictures/Camera";

	BString cameraName("Camera");
	camera_device_info* info = fCameras->ItemAt(fCameraIndex);
	if (info != NULL && !info->name.IsEmpty())
		cameraName = info->name;

	BPath saved;
	status_t status = PhotoWriter::Save(frame, directory.String(),
		cameraName.String(), 1, &saved);
	delete frame;
	if (status != B_OK) {
		char text[64];
		snprintf(text, sizeof(text), "Save failed (%s)", strerror(status));
		fStatusLabel->SetText(text);
		return;
	}

	fLastPath = saved;
	fThumbButton->SetEnabled(true);
	fStatusLabel->SetText(saved.Leaf());
}


void
CameraWindow::_StartRecording()
{
	BMediaGraph* graph = BMediaGraph::Instance();
	if (graph == NULL || fSource == NULL || !fSource->IsStarted())
		return;

	BPath userDir;
	if (find_directory(B_USER_DIRECTORY, &userDir, true) != B_OK)
		return;
	BString directory(userDir.Path());
	directory << "/Videos/Camera";
	if (create_directory(directory.String(), 0755) != B_OK) {
		fStatusLabel->SetText(B_TRANSLATE("Cannot create Videos/Camera"));
		return;
	}

	time_t now = time(NULL);
	struct tm parts;
	localtime_r(&now, &parts);
	char name[64];
	snprintf(name, sizeof(name), "Video-%04d%02d%02d-%02d%02d%02d.webm",
		parts.tm_year + 1900, parts.tm_mon + 1, parts.tm_mday,
		parts.tm_hour, parts.tm_min, parts.tm_sec);
	BString path(directory);
	path << "/" << name;

	fRecorder->SetFormat(_RawVideoFormat(fWidth, fHeight, fFrameRate));
	fRecorder->SetAudioFormat(_RawAudioFormat());
	status_t status = fRecorder->SetOutputFile(path.String(),
		_Vp8Encoding(), _OpusEncoding());
	if (status != B_OK) {
		char text[64];
		snprintf(text, sizeof(text), "Record init failed (%s)",
			strerror(status));
		fStatusLabel->SetText(text);
		return;
	}

	BMediaOutput* recordOutput = fSplitter->AddOutput();
	if (recordOutput == NULL
		|| graph->Connect(recordOutput, fRecorder->VideoInput()) != B_OK) {
		fStatusLabel->SetText(B_TRANSLATE("Video link failed"));
		fRecorder->ClearOutputFile();
		return;
	}

	// Without a microphone the file carries video only.
	fRecorder->SetAudioSource(fMicId);
	status = fRecorder->Start();
	if (status != B_OK) {
		fStatusLabel->SetText(B_TRANSLATE("Record start failed"));
		fSplitter->RemoveOutput(recordOutput);
		fRecorder->ClearOutputFile();
		return;
	}

	fRecording = true;
	fRecordStart = system_time();
	fLastPath.SetTo(path.String());
	fThumbButton->SetEnabled(true);
	fShutterButton->SetLabel(B_TRANSLATE("Stop"));
	delete fTicker;
	fTicker = new BMessageRunner(this, new BMessage(kMsgRecordTick), 500000);
	if (!fRecorder->HasAudioSource())
		fStatusLabel->SetText(B_TRANSLATE("REC (no microphone)"));
}


void
CameraWindow::_StopRecording()
{
	if (!fRecording)
		return;

	fRecording = false;
	delete fTicker;
	fTicker = NULL;

	fRecorder->Stop();

	BMediaGraph* graph = BMediaGraph::Instance();
	if (graph != NULL) {
		// Output 0 is the preview tap; the recorder holds the others.
		while (fSplitter->CountOutputs() > 1)
			fSplitter->RemoveOutput(fSplitter->OutputAt(1));
	}
	fRecorder->ClearOutputFile();

	fShutterButton->SetLabel(B_TRANSLATE("Record"));
	if (fLastPath.Path() != NULL)
		fStatusLabel->SetText(fLastPath.Leaf());
}


void
CameraWindow::_PlayShutter()
{
	entry_ref ref;
	if (((CameraApp*)be_app)->ShutterSoundRef(&ref) == B_OK)
		play_sound(&ref, true, false, true);
}


void
CameraWindow::_LoadSettings()
{
	BMessage* settings = ((CameraApp*)be_app)->Settings();

	settings->FindBool("grid", &fGrid);
	settings->FindBool("mirror", &fMirrorEnabled);
	settings->FindString("camera", &fCameraStableId);
	settings->FindString("filter", &fFilterId);

	int32 width = 0;
	int32 height = 0;
	float rate = 0;
	if (settings->FindInt32("width", &width) == B_OK
		&& settings->FindInt32("height", &height) == B_OK
		&& width > 0 && height > 0) {
		fWidth = (uint32)width;
		fHeight = (uint32)height;
		if (settings->FindFloat("fps", &rate) == B_OK && rate > 0)
			fFrameRate = rate;
		fHasStoredSize = true;
	}

	int32 mic = 0;
	if (settings->FindInt32("mic", &mic) == B_OK)
		fMicId = (media_client_id)mic;

	int32 mode = 0;
	if (settings->FindInt32("mode", &mode) == B_OK) {
		_SetMode(mode);
		BMenuItem* item = fModeMenu->ItemAt(mode);
		if (item != NULL)
			item->SetMarked(true);
	}

	_RefreshMicMenu();
	_RefreshCameraMenu();
	_RefreshResolutionMenu();
	fView->SetGridVisible(fGrid);

	if (fFilterId != "none")
		_SetFilter(fFilterId.String());

	_OpenCamera(fCameraIndex);
}


void
CameraWindow::_StoreSettings()
{
	BMessage* settings = ((CameraApp*)be_app)->Settings();

	settings->RemoveName("mode");
	settings->AddInt32("mode", fMode);
	settings->RemoveName("grid");
	settings->AddBool("grid", fGrid);
	settings->RemoveName("mirror");
	settings->AddBool("mirror", fMirrorEnabled);
	settings->RemoveName("width");
	settings->AddInt32("width", (int32)fWidth);
	settings->RemoveName("height");
	settings->AddInt32("height", (int32)fHeight);
	settings->RemoveName("fps");
	settings->AddFloat("fps", fFrameRate);
	settings->RemoveName("mic");
	settings->AddInt32("mic", (int32)fMicId);
	settings->RemoveName("camera");
	settings->AddString("camera", fCameraStableId);

	settings->RemoveName("filter");
	settings->AddString("filter", fFilterId);
}


status_t
CameraWindow::_RunTimer()
{
	bigtime_t delay = (bigtime_t)fTimerDelay * 1000000LL;
	while (delay > 0 && !fQuitRequested) {
		const bigtime_t slice = delay > 100000 ? 100000 : delay;
		snooze(slice);
		delay -= slice;
	}
	if (!fQuitRequested)
		PostMessage(kMsgCaptureNow);
	return 0;
}
