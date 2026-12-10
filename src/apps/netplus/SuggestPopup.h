/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the LGPL License.
 */
#ifndef _SUGGEST_POPUP_H
#define _SUGGEST_POPUP_H


#include <OS.h>
#include <Rect.h>
#include <Window.h>

#include "SuggestModel.h"

#include <string>
#include <vector>


class BMessenger;
class SuggestPopupView;


enum {
	kSuggestUpdate = 'sgup'
		// "text"/"title" string arrays plus "kind", "match_start",
		// "match_length" and "selection" int32
};


/*!	Autocomplete dropdown under the URL bar: a borderless floating
	window that never takes focus, so the address field keeps the
	keystrokes while the list tracks the typing. Accepts send
	MSG_SUGGEST_ACCEPTED with "url" back to the owner view, and
	MSG_SUGGEST_SEARCH_WITH with "engine" from the picker row.
*/
class SuggestPopup : public BWindow {
public:
								SuggestPopup(const BMessenger& owner);
	virtual						~SuggestPopup();

	virtual bool				QuitRequested();
	virtual void				MessageReceived(BMessage* message);

			// fieldFrame: the field's frame in screen coordinates.
			// The list opens under it, field-wide, clamped to the
			// screen the way BMenu::_CalcFrame does.
			void				Go(BRect fieldFrame);

			void				Update(const std::vector<SuggestMatch>&
									matches, int32_t selection);

			// Engine marked in the "Search with" row; -1 marks
			// none.
			void				SetSearchEngine(int32_t index);

private:
	friend class SuggestPopupView;

			SuggestPopupView*	fView;
			BMessenger*			fOwner;
};


#endif // _SUGGEST_POPUP_H
