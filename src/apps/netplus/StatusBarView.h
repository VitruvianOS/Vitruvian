/*
 * Copyright 2026, VitruvianOS Project.
 * Distributed under the terms of the LGPL License.
 */
#ifndef STATUS_BAR_VIEW_H
#define STATUS_BAR_VIEW_H


#include <String.h>
#include <View.h>


// Link and error text floating over the page's bottom-left corner;
// hidden while there is nothing to say.
class StatusBarView : public BView {
public:
								StatusBarView();
	virtual						~StatusBarView();

	virtual void				Draw(BRect updateRect);

			void				SetStatusText(const char* text);
			void				Relayout();

private:
			BString				fText;
};


#endif // STATUS_BAR_VIEW_H
