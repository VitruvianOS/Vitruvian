/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the LGPL License.
 */
#ifndef _URL_BAR_VIEW_H
#define _URL_BAR_VIEW_H


#include <View.h>

#include <string>

#include "SuggestModel.h"


class BBitmap;
class BMessage;
class BWebBookmarks;
class HistoryStore;
class SuggestPopup;
class UrlTextView;


// Values for SetSecurityState, computed by the window from the
// scheme and the TLS report.
enum UrlSecurityState {
	kUrlSecurityLocal = 0,
	kUrlSecurityHttp = 1,
	kUrlSecurityHttps = 2,
	kUrlSecurityCertError = 3,
	kUrlSecurityMixed = 4
};


/*!	Address field with an autocomplete dropdown and the connection
	security icon at the left. A custom text view instead of
	BTextControl: the inner view reports every edit, so suggestions
	track the typing without polling.
*/
class UrlBarView : public BView {
public:
								UrlBarView(BRect frame);
	virtual						~UrlBarView();

	virtual void				DetachedFromWindow();
	virtual void				Draw(BRect updateRect);
	virtual void				MouseDown(BPoint where);
	virtual void				MessageReceived(BMessage* message);
	virtual	void				MakeFocus(bool focused = true);

			void				SetHistorySource(HistoryStore* store);
			void				SetBookmarkSource(BWebBookmarks* bookmarks);
			void				SetSearchTemplate(const char* urlTemplate);

			const char*			Text() const;
			void				SetText(const char* text);
			void				SelectAll();
			void				FocusSearch();
			void				HideSuggestions();

			// UrlSecurityState value.
			void				SetSecurityState(uint8 state);
			// <0 hides the line.
			void				SetLoadProgress(double progress);
			// Takes ownership; may be NULL.
			void				SetPageIcon(BBitmap* icon);
			void				SetBookmarked(bool bookmarked);
			void				SetPermissionLabels(
								const std::vector<std::string>& labels);

private:
			friend class UrlTextView;

			void				_TextChanged();
			void				_MoveSelection(int32_t delta);
			void				_UpdateInlineCompletion();
			void				_AcceptSuggestion(int32_t index);
			// Engine whose template the bar searches with; -1 when
			// none matches.
			int32_t				_SearchEngineIndex() const;
			void				_Submit();
			void				_EscapePressed();
			void				_ShowEditContextMenu(BPoint where);
			void				_HideSuggestions();
			void				_DrawLock(BRect rect, bool closed);
			BRect				_IconRect() const;
			BRect				_StarRect() const;
			BRect				_PermRect(int32_t index) const;
			void				_ApplyDisplayFormat();
			void				_ApplyEditFormat();

			UrlTextView*		fTextView;
			SuggestPopup*		fPopup;
			SuggestModel		fModel;
			HistoryStore*		fHistory;
			BWebBookmarks*		fBookmarks;
			BBitmap*			fPageIcon;
			int32				fSelection;
			std::string			fSearchTemplate;
			uint8				fSecurity;
			bool				fBlockNotify;
			bool				fBookmarked;
			bool				fSearchMode;
			bool				fInlineActive;
			double				fProgress;
			std::string			fPageURL;
			std::string			fInlineLatched;
			std::vector<std::string>	fPermissions;
};


#endif // _URL_BAR_VIEW_H
