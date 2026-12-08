/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#ifndef CAMERA_SECTION_VIEW_H
#define CAMERA_SECTION_VIEW_H


#include <Box.h>
#include <ScrollView.h>
#include <Button.h>
#include <CheckBox.h>
#include <ListView.h>
#include <Message.h>
#include <Slider.h>
#include <StringView.h>
#include <GroupView.h>

#include <media2/CameraSource.h>

#include "CameraPreviewView.h"


class CameraDeviceListItem;


class CameraSectionView : public BGroupView {
public:
								CameraSectionView();
	virtual						~CameraSectionView();

	virtual	void				AttachedToWindow();
	virtual	void				DetachedFromWindow();
	virtual	void				MessageReceived(BMessage* message);

			// Camera is opened on Activate and released on Deactivate.
			void				Activate();
			void				Deactivate();
			void				NotifyChanged();

private:
			void				_BuildInterface();
			void				RefreshDevices();
			void				_SelectDevice(media_client_id id);
			void				_UpdateControls();
			void				_SetEmptyState(bool empty);
			void				_SaveDeviceSettings();
			void				_ReleaseCamera();

			BListView*			fDeviceList;
			BScrollView*		fDeviceScroll;
			CameraPreviewView*	fPreview;
			BStringView*		fStatusLabel;
			BStringView*		fEmptyView;
			BBox*				fControlsBox;
			BButton*			fDefaultButton;
			BButton*			fResetButton;
			BCheckBox*			fMirrorCheck;
			BSlider*			fBrightnessSlider;
			BSlider*			fContrastSlider;
			BSlider*			fExposureSlider;
			BSlider*			fWhiteBalanceSlider;

			BCameraSource*		fCamera;
			media_client_id		fSelectedId;
			BString				fSelectedStableId;
			bool				fActive;
			bool				fDirty;
};


#endif
