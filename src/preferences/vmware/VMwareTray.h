// Copyright 2026, Angelo Scarnà. All rights reserved.
// Distributed under the terms of the MIT License.

#ifndef VMWARE_TRAY_H
#define VMWARE_TRAY_H


#include <View.h>


class BBitmap;


// The Deskbar icon: its menu turns the features on and off.
class VMwareTray : public BView {
public:
								VMwareTray(BRect frame);
								VMwareTray(BMessage* archive);
	virtual						~VMwareTray();

	static	VMwareTray*			Instantiate(BMessage* archive);
	virtual	status_t			Archive(BMessage* archive,
									bool deep = true) const;

	virtual	void				AttachedToWindow();
	virtual	void				Draw(BRect updateRect);
	virtual	void				MouseDown(BPoint where);
	virtual	void				MessageReceived(BMessage* message);

	// Adds or removes the icon; not to be called from inside Deskbar.
	static	status_t			Show(bool show);

private:
			void				_LoadIcon();

			BBitmap*			fIcon;
};


#endif	// VMWARE_TRAY_H
