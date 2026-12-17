// Aseprite
// Copyright (C) 2026-present  Igara Studio S.A.
//
// This program is distributed under the terms of
// the End-User License Agreement for Aseprite.

#ifndef APP_UI_TOOLSET_TREE_H_INCLUDED
#define APP_UI_TOOLSET_TREE_H_INCLUDED

#include "app/ui/tree.h"
#include "obs/connection.h"
#include "ui/timer.h"

namespace app {

class ToolsetTree : public Tree {
public:
  ToolsetTree();
  void updateGroupName(TreeNode* group);
  bool isDirty() const { return m_dirty; }

protected:
  bool onProcessMessage(Message* msg) override;
  void onPaint(PaintEvent& ev) override;
  void onInitTheme(InitThemeEvent& ev) override;
  void onSizeHint(SizeHintEvent& ev) override;

private:
  enum class DropPos { Before, Inside, After };

  void showPopup();
  void removeGroupIfEmpty(TreeNode* group);
  TreeNode* createNewGroup();
  TreeNode* nodeAtY(int y, int* outNodeY = nullptr) const;

  struct {
    int rowHeight = 0;
    int itemSpacing = 0;
    int depthSpacing = 0;
    Theme::TextColors textColors;
    skin::SkinPartPtr openEye;
    skin::SkinPartPtr closedEye;
  } m_themeCache;

  Timer m_dragTimer;
  TreeNode* m_dragCandidate = nullptr;
  TreeNode* m_dragNode = nullptr;
  TreeNode* m_dropTarget = nullptr;
  DropPos m_dropPos = DropPos::Before;
  gfx::Point m_dragMousePos;
  gfx::Point m_dragOffset;
  TreeNode* m_hotNode = nullptr;
  bool m_dirty = false;
  obs::scoped_connection m_rightClickConn;
};

} // namespace app

#endif // APP_UI_TOOLSET_TREE_H_INCLUDED
