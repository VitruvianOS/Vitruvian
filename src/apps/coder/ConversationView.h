/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 */

#ifndef _CONVERSATION_VIEW_H
#define _CONVERSATION_VIEW_H

#include <ListView.h>
#include <ObjectList.h>
#include <String.h>


class BFont;
class BView;


// One row of the conversation: a prompt, a chunk of streamed text, a
// status line, an error, or a collapsible tool call.
class CoderItem : public BListItem {
public:
	enum ItemKind {
		kPrompt,
		kText,
		kStatus,
		kError,
		kAsk,
		kTool
	};

					CoderItem(ItemKind kind, const BString& text);
	virtual				~CoderItem();

	virtual	void			DrawItem(BView* owner, BRect frame,
					bool complete = false);
	virtual	void			Update(BView* owner, const BFont* font);

	ItemKind			Kind() const;
	const BString&			Text() const;

	void				SetText(const BString& text);
	void				AppendText(const BString& text);

	// tool rows: header is the tool name, summary/result fill in later
	void				SetToolHeader(const BString& name);
	void				SetToolResult(bool ok, const BString& summary,
					const BString& details);
	bool				IsToolDone() const;
	void				SetToolExpanded(bool expanded);
	bool				IsToolExpanded() const;

private:
	void				_Wrap(float width, const BFont* font);

	ItemKind			fKind;
	BString				fText;		// header / body
	BString				fSummary;	// tool result line
	BString				fDetails;	// tool result head
	BObjectList<BString>		fLines;
	BObjectList<BString>		fDetailLines;
	bool				fDirty;
	bool				fToolDone;
	bool				fToolExpanded;
};


class ConversationView : public BListView {
public:
					ConversationView(const char* name);

	void				AddPrompt(const BString& text);
	CoderItem*			AddText(const BString& text);
	CoderItem*			AddStatus(const BString& text);
	void				AddError(const BString& text);
	CoderItem*			AddAsk();
	CoderItem*			AddTool(const BString& name);

	void				AppendTo(CoderItem* item, const BString& text);
	void				RefreshItem(CoderItem* item);

	virtual	void			FrameResized(float newWidth, float newHeight);
	virtual	void			MouseDown(BPoint where);

	void				ScrollToEnd();

private:
	void				_RewrapAll();
};


#endif // _CONVERSATION_VIEW_H
