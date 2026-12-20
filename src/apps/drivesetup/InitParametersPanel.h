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


#include "AbstractParametersPanel.h"


class BCheckBox;
class BMenuField;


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

private:
			void				_CreateBtrfsControls(const BString& diskSystem);

			BTextControl*		fNameTextControl;
			BCheckBox*			fCompressCheckBox;
			BMenuField*			fRaidMenuField;
			BTextControl*		fLogDeviceTextControl;
			BTextControl*		fLogSizeTextControl;
			bool				fExternalLog;

			static	void			AppendOption(BString& parameters,
									const char* key, const char* text);
};


#endif // INIT_PARAMETERS_PANEL_H
