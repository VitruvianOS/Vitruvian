/*
 * Copyright 2008-2013 Haiku, Inc. All rights reserved.
 * Distributed under the terms of the MIT license.
 *
 * Authors:
 *		Stephan Aßmus <superstippi@gmx.de>
 *		Axel Dörfler, axeld@pinc-software.de.
 */
#ifndef INIT_PARAMETERS_PANEL_H
#define INIT_PARAMETERS_PANEL_H


#include <List.h>

#include "AbstractParametersPanel.h"


class BMenu;


class BBox;
class BCheckBox;
class BGroupView;
class BMenuField;
class BStringView;


class InitParametersPanel : public AbstractParametersPanel {
public:
								InitParametersPanel(BWindow* window,
									const BString& diskSystem,
									BPartition* partition);
	virtual						~InitParametersPanel();

			status_t			Go(BString& name, BString& parameters);

protected:
	virtual bool				NeedsEditor() const;
	virtual status_t			ParametersReceived(BString& parameters,
									BMessage& storage);
	virtual	void				AddControls(BLayoutBuilder::Group<>& builder,
									BView* editorView);

public:
	virtual	void				MessageReceived(BMessage* message);

private:
			void				_CreateBtrfsControls(const BString& diskSystem,
									BPartition* partition);
			void				_FindCandidates(BPartition* partition);
			int32				_DeviceCount() const;
			void				_UpdateProfiles();
			void				_FillProfileMenu(BMenu* menu,
									const char* const* profiles,
									int32 count, const char* defaultProfile,
									bool keepChoice);
			void				_UpdateSummary();
			BString				_Profile(BMenuField* field) const;

			BTextControl*		fNameTextControl;
			BMenuField*			fCompressMenuField;
			BCheckBox*			fMultiCheckBox;
			BStringView*		fAdvancedView;
			BBox*				fDeviceBox;
			BMenuField*			fDataMenuField;
			BMenuField*			fMetadataMenuField;
			BStringView*		fSpaceView;
			BStringView*		fExplainView;
			BList				fCandidates;
			off_t				fTargetSize;
			bool				fProfilesTouched;
			BTextControl*		fLogDeviceTextControl;
			BTextControl*		fLogSizeTextControl;
			bool				fExternalLog;

			static	void			AppendOption(BString& parameters,
									const char* key, const char* text);
};


#endif // INIT_PARAMETERS_PANEL_H
