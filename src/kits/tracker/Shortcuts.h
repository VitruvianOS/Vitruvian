/*
 * Copyright 2020-2024 Haiku, Inc. All rights reserved.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		John Scipione, jscipione@gmail.com
 */
#ifndef _SHORTCUTS_H
#define _SHORTCUTS_H


#include <SupportDefs.h>

#include "ContainerWindow.h"


class BMenu;
class BMenuItem;


namespace BPrivate {

class BPoseView;


class TShortcuts {
public:
								TShortcuts();
								TShortcuts(BContainerWindow* window);

			// build item

			BMenuItem*			AddOnsItem() const;
			const char*			AddOnsLabel() const;

			BMenuItem*			ArrangeByItem() const;
			const char*			ArrangeByLabel() const;

			BMenuItem*			AddPrinterItem() const;
			const char*			AddPrinterLabel() const;

			BMenuItem*			CleanupItem() const;
			const char*			CleanupLabel() const;
			int32				CleanupCommand() const;

			BMenuItem*			CloseItem() const;
			const char*			CloseLabel() const;
			int32				CloseCommand() const;

			BMenuItem*			CloseAllInWorkspaceItem() const;
			const char*			CloseAllInWorkspaceLabel() const;

			BMenuItem*			CopyItem() const;
			const char*			CopyLabel() const;
			int32				CopyCommand() const;

			BMenuItem*			CopyToItem();
			BMenuItem*			CopyToItem(BMenu*);
			const char*			CopyToLabel() const;

			BMenuItem*			CreateLinkItem();
			BMenuItem*			CreateLinkItem(BMenu*);
			const char*			CreateLinkLabel() const;
			int32				CreateLinkCommand() const;

			BMenuItem*			CreateLinkHereItem() const;
			const char*			CreateLinkHereLabel() const;
			int32				CreateLinkHereCommand() const;

			BMenuItem*			CutItem() const;
			const char*			CutLabel() const;
			int32				CutCommand() const;

			BMenuItem*			DeleteItem();
			const char*			DeleteLabel() const;

			BMenuItem*			DuplicateItem() const;
			const char*			DuplicateLabel() const;

			BMenuItem*			EditNameItem() const;
			const char*			EditNameLabel() const;

			BMenuItem*			EditQueryItem() const;
			const char*			EditQueryLabel() const;

			BMenuItem*			EmptyTrashItem() const;
			const char*			EmptyTrashLabel() const;

			BMenuItem*			FindItem();
			const char*			FindLabel() const;

			BMenuItem*			GetInfoItem() const;
			const char*			GetInfoLabel() const;

			BMenuItem*			IdentifyItem() const;
			const char*			IdentifyLabel() const;

			BMenuItem*			InvertSelectionItem() const;
			const char*			InvertSelectionLabel() const;

			BMenuItem*			MakeActivePrinterItem() const;
			const char*			MakeActivePrinterLabel() const;

			BMenuItem*			MountItem();
			BMenuItem*			MountItem(BMenu*);
			const char*			MountLabel() const;

			BMenuItem*			MoveToItem();
			BMenuItem*			MoveToItem(BMenu*);
			const char*			MoveToLabel() const;

			BMenuItem*			MoveToTrashItem() const;
			const char*			MoveToTrashLabel() const;
			int32				MoveToTrashCommand() const;

			BMenuItem*			NewFolderItem() const;
			const char*			NewFolderLabel() const;

			BMenuItem*			NewTemplatesItem();
			BMenuItem*			NewTemplatesItem(BMenu*);
			const char*			NewTemplatesLabel() const;

			BMenuItem*			OpenItem() const;
			const char*			OpenLabel() const;

			BMenuItem*			OpenParentItem() const;
			const char*			OpenParentLabel() const;

			BMenuItem*			OpenWithItem();
			BMenuItem*			OpenWithItem(BMenu*);
			const char*			OpenWithLabel() const;

			BMenuItem*			PasteItem() const;
			const char*			PasteLabel() const;
			int32				PasteCommand() const;

			BMenuItem*			RestoreItem() const;
			const char*			RestoreLabel() const;

			BMenuItem*			ReverseOrderItem() const;
			const char*			ReverseOrderLabel() const;

			BMenuItem*			ResizeToFitItem() const;
			const char*			ResizeToFitLabel() const;

			BMenuItem*			SelectItem() const;
			const char*			SelectLabel() const;

			BMenuItem*			SelectAllItem() const;
			const char*			SelectAllLabel() const;

			BMenuItem*			UnmountItem() const;
			const char*			UnmountLabel() const;

			// update item

			void				Update(BMenu*);

			void				UpdateAddOnsItem(BMenuItem*) const;
			void				UpdateAddPrinterItem(BMenuItem*) const;
			void				UpdateArrangeByItem(BMenuItem*) const;
			void				UpdateCleanupItem(BMenuItem*) const;
			void				UpdateCloseAllInWorkspaceItem(BMenuItem*) const;
			void				UpdateCloseItem(BMenuItem*) const;
			void				UpdateCopyItem(BMenuItem*) const;
			void				UpdateCopyToItem(BMenuItem*) const;
			void				UpdateCreateLinkItem(BMenuItem*) const;
			void				UpdateCreateLinkHereItem(BMenuItem*) const;
			void				UpdateCutItem(BMenuItem*) const;
			void				UpdateDeleteItem(BMenuItem*) const;
			void				UpdateDuplicateItem(BMenuItem*) const;
			void				UpdateEditNameItem(BMenuItem*) const;
			void				UpdateEditQueryItem(BMenuItem*) const;
			void				UpdateEmptyTrashItem(BMenuItem*) const;
			void				UpdateFindItem(BMenuItem*) const;
			void				UpdateGetInfoItem(BMenuItem*) const;
			void				UpdateIdentifyItem(BMenuItem*) const;
			void				UpdateInvertSelectionItem(BMenuItem*) const;
			void				UpdateMakeActivePrinterItem(BMenuItem*) const;
			void				UpdateMoveToItem(BMenuItem*) const;
			void				UpdateMoveToTrashItem(BMenuItem*) const;
			void				UpdateNewFolderItem(BMenuItem*) const;
			void				UpdateNewTemplatesItem(BMenuItem*) const;
			void				UpdateOpenItem(BMenuItem*) const;
			void				UpdateOpenParentItem(BMenuItem*) const;
			void				UpdateOpenWithItem(BMenuItem*) const;
			void				UpdatePasteItem(BMenuItem*) const;
			void				UpdateResizeToFitItem(BMenuItem*) const;
			void				UpdateRestoreItem(BMenuItem*) const;
			void				UpdateReverseOrderItem(BMenuItem*) const;
			void				UpdateSelectItem(BMenuItem*) const;
			void				UpdateSelectAllItem(BMenuItem*) const;
			void				UpdateUnmountItem(BMenuItem*) const;

			// convenience methods

			BMenuItem*			FindItem(BMenu* menu, int32 command1, int32 command2);
			BPoseView*			PoseView() const;

			bool				IsCurrentFocusOnTextView() const;
			bool				IsDesktop() const;
			bool				IsPrintersDir() const;
			bool				IsQuery() const;
			bool				IsQueryTemplate() const;
			bool				IsRoot() const;
			bool				InTrash() const;
			bool				IsTrash() const;
			bool				IsVirtualDirectory() const;
			bool				IsVolume() const;
			bool				HasSelection() const;
			bool				SelectionIsReadOnly() const;
			bool				TargetIsReadOnly() const;

private:
			BContainerWindow*	fContainerWindow;
			bool				fInWindow;
};


inline BPoseView*
TShortcuts::PoseView() const
{
	return fInWindow ? fContainerWindow->PoseView() : NULL;
}

} // namespace BPrivate

using namespace BPrivate;


#endif // _SHORTCUTS_H
