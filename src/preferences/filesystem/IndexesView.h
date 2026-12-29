/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef _INDEXES_VIEW_H
#define _INDEXES_VIEW_H


#include <View.h>


class BButton;
class BMessageRunner;
class BCheckBox;
class BColumnListView;
class BStringView;


class IndexesView : public BView {
public:
								IndexesView();
	virtual						~IndexesView();

	virtual	void				AttachedToWindow();
	virtual	void				DetachedFromWindow();
	virtual	void				MessageReceived(BMessage* message);

			void				SetVolume(dev_t device);

private:
			void				_Refresh();
			void				_FillIndexes();
			void				_SetPolling(bool poll);
			void				_UpdateControls();
			void				_SetStatus(const char* text);
			void				_ApplyPolicy();
			void				_Add(BMessage* message);
			void				_AskNewIndex();
			void				_Remove();
			void				_Rebuild();
			const char*			_SelectedName() const;
			bool				_NeedsHelper(status_t status) const;
			void				_RunHelper(const char* command,
									const char* arg1 = NULL,
									const char* arg2 = NULL);
			void				_HelperDone(BMessage* message);
	static	status_t			_HelperThread(void* data);

			BCheckBox*			fQueries;
			BCheckBox*			fIndexing;
			BColumnListView*	fList;
			BStringView*		fStatus;
			BButton*			fAdd;
			BButton*			fRemove;
			BButton*			fRebuild;

			BMessageRunner*		fPollRunner;
			dev_t				fDevice;
			bool				fSupported;
			bool				fBusy;
};


#endif	// _INDEXES_VIEW_H
