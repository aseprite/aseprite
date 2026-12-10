// Aseprite
// Copyright (C) 2026-present  Igara Studio S.A.
//
// This program is distributed under the terms of
// the End-User License Agreement for Aseprite.

#include "app/ui/toolset_tree.h"

#include "app/i18n/strings.h"
#include "base/replace_string.h"
#include "base/string.h"
#include "skin/skin_theme.h"
#include "text/font_metrics.h"
#include "ui/alert.h"
#include "ui/box.h"
#include "ui/button.h"
#include "ui/entry.h"
#include "ui/menu.h"
#include "ui/message.h"
#include "ui/paint_event.h"
#include "ui/scale.h"
#include "ui/size_hint_event.h"
#include "ui/utf8_range_builder.h"
#include "ui/view.h"
#include "ui/window.h"

using namespace text;

namespace app {

using namespace ui;
using namespace app::skin;

static std::string groupNameToId(const std::string& name)
{
  std::string id = base::string_to_lower(name);
  base::replace_string(id, " ", "_");
  return id;
}

ToolsetTree::ToolsetTree() : m_dragTimer(300, this)
{
  setShowRoot(false);
  initTheme();
  m_rightClickConn = RightClickItem.connect(&ToolsetTree::showPopup, this);
}

TreeNode* ToolsetTree::createNewGroup()
{
  std::string baseName = base::string_to_upper(Strings::options_toolset_new_group());
  int n = 1;
  for (bool found = true; found; ++n) {
    found = false;
    std::string candidateId = groupNameToId(fmt::format("{} {}", baseName, n));
    for (auto* g = firstNode(); g; g = g->next()) {
      if (g->id() == candidateId) {
        found = true;
        break;
      }
    }
  }
  std::string groupName = fmt::format("{} {}", baseName, n - 1);
  auto* newGroup = new TreeNode(groupName);
  newGroup->setId(groupNameToId(groupName));
  return newGroup;
}

void ToolsetTree::startRename(TreeNode* node)
{
  ASSERT(node && node->parent() == root());

  Window dlg(Window::WithTitleBar, Strings::toolset_tree_rename_title());
  auto* box = new VBox();
  auto* entry = new Entry(256);
  auto* buttonsRow = new HBox();
  auto* buttons = new Box(HORIZONTAL | HOMOGENEOUS);
  auto* okBtn = new Button(Strings::general_ok());
  auto* cancelBtn = new Button(Strings::general_cancel());

  entry->setMinSize(gfx::Size(ui::guiscale() * 64, 0));
  entry->setText(node->text());
  entry->selectAllText();

  okBtn->processMnemonicFromText();
  cancelBtn->processMnemonicFromText();
  okBtn->setMinSize(gfx::Size(ui::guiscale() * 60, 0));
  cancelBtn->setMinSize(gfx::Size(ui::guiscale() * 60, 0));

  buttons->addChild(okBtn);
  buttons->addChild(cancelBtn);
  buttonsRow->addChild(new BoxFiller());
  buttonsRow->addChild(buttons);
  box->addChild(entry);
  box->addChild(buttonsRow);
  dlg.addChild(box);

  okBtn->Click.connect([&dlg, okBtn] { dlg.closeWindow(okBtn); });
  cancelBtn->Click.connect([&dlg, cancelBtn] { dlg.closeWindow(cancelBtn); });

  for (;;) {
    dlg.remapWindow();
    dlg.centerWindow();
    dlg.openWindowInForeground();

    if (dlg.closer() != okBtn)
      break;

    std::string newText = entry->text();
    if (newText.empty())
      break;

    std::string newId = groupNameToId(newText);
    bool duplicate = false;
    for (auto* g = root()->firstChild(); g; g = g->next()) {
      if (g != node && g->id() == newId) {
        duplicate = true;
        break;
      }
    }

    if (duplicate) {
      Alert::show(Strings::alerts_duplicate_group_id(newId));
      continue;
    }

    node->setText(newText);
    node->setId(newId);
    node->setTextBlob(nullptr);
    invalidate();
    break;
  }
}

TreeNode* ToolsetTree::nodeAtY(int y, int* outNodeY) const
{
  int nodeY = border().top();
  for (auto* node = firstNode(); node; node = node->nextInTree()) {
    int nextNodeY = nodeY + nodeHeight(node);
    if (y >= nodeY && y < nextNodeY) {
      if (outNodeY)
        *outNodeY = nodeY;
      return node;
    }
    nodeY = nextNodeY;
  }
  return nullptr;
}

bool ToolsetTree::onProcessMessage(Message* msg)
{
  switch (msg->type()) {
    case kDoubleClickMessage:
    case kMouseDownMessage:   {
      auto* mouseMsg = static_cast<MouseMessage*>(msg);
      const gfx::PointF offsetPos(mouseMsg->position() - childrenBounds().origin() -
                                  gfx::Point(border().left(), 0));
      auto* node = nodeAtY(offsetPos.y);
      const int eyeW = m_themeCache.openEye ? m_themeCache.openEye->size().w : 0;
      if (mouseMsg->left() && node && eyeW > 0 && offsetPos.x >= 0 && offsetPos.x < eyeW) {
        auto* parent = node->parent();
        bool nodeVisible = node->isVisible() && parent->isVisible();

        if (nodeVisible) {
          node->setVisible(false);
          if (parent && parent != root()) {
            bool hasVisibleTools = false;
            for (auto* child = parent->firstChild(); child; child = child->next()) {
              if (child->isVisible()) {
                hasVisibleTools = true;
                break;
              }
            }
            if (!hasVisibleTools)
              parent->setVisible(false);
          }
        }
        else {
          node->setVisible(true);
          if (parent == root() && node->hasChildren()) {
            bool hasVisibleTools = false;
            for (auto* child = node->firstChild(); child; child = child->next()) {
              if (child->isVisible()) {
                hasVisibleTools = true;
                break;
              }
            }
            if (!hasVisibleTools)
              node->firstChild()->setVisible(true);
          }
          else if (parent != root() && !parent->isVisible())
            parent->setVisible(true);
        }

        invalidate();
        return true;
      }
      const bool handled = Tree::onProcessMessage(msg);
      if (handled && !m_dragNode && selected()) {
        m_dragCandidate = selected();
        m_dragMousePos = mouseMsg->position();
        m_dragTimer.start();
      }
      return handled;
    }
    case kMouseLeaveMessage:
      if (m_hotNode) {
        m_hotNode = nullptr;
        invalidate();
      }
      break;

    case kMouseMoveMessage: {
      auto* mouseMsg = static_cast<MouseMessage*>(msg);
      const gfx::PointF offsetPos(mouseMsg->position() - childrenBounds().origin() -
                                  gfx::Point(border().left(), 0));
      auto* node = nodeAtY(offsetPos.y);

      if (!m_dragNode && m_hotNode != node) {
        m_hotNode = node;
        invalidate();
      }

      if (m_dragNode) {
        m_dragMousePos = mouseMsg->position();
        int targetNodeY = 0;
        auto* target = nodeAtY(offsetPos.y, &targetNodeY);
        const bool dragIsGroup = (m_dragNode->parent() == root());
        const bool dragIsTool = !dragIsGroup;
        const bool targetIsGroup = target && (target->parent() == root());

        if (target && target != m_dragNode && (dragIsTool || targetIsGroup)) {
          m_dropTarget = target;
          const int h = nodeHeight(target);
          const int relY = offsetPos.y - targetNodeY;
          if (targetIsGroup && dragIsTool) {
            if (relY < h / 4)
              m_dropPos = DropPos::Before;
            else if (relY > h * 3 / 4)
              m_dropPos = DropPos::After;
            else
              m_dropPos = DropPos::Inside;
          }
          else {
            m_dropPos = (relY < h / 2) ? DropPos::Before : DropPos::After;
          }

          const bool samePosition =
            (m_dropPos == DropPos::After && m_dropTarget->next() == m_dragNode) ||
            (m_dropPos == DropPos::Before && m_dropTarget->prev() == m_dragNode);

          if (samePosition || (dragIsGroup && m_dropTarget && m_dropPos == DropPos::After &&
                               m_dropTarget->hasChildren() && !m_dropTarget->isCollapsed()))
            m_dropTarget = nullptr;
        }
        else {
          m_dropTarget = nullptr;
        }

        invalidate();
        return true;
      }

      if (m_dragTimer.isRunning())
        return true;

      break;
    }
    case kMouseUpMessage: {
      m_dragTimer.stop();

      if (m_dragNode && m_dropTarget && m_dropTarget != m_dragNode) {
        auto* oldParent = m_dragNode->parent();
        const bool dragIsTool = oldParent != root();
        if (oldParent)
          oldParent->removeChild(m_dragNode);

        if (m_dropPos == DropPos::Inside) {
          if (m_dropTarget->hasChildren())
            m_dropTarget->insertChildBefore(m_dragNode, m_dropTarget->firstChild());
          else
            m_dropTarget->addChild(m_dragNode);
          m_dropTarget->setIcon(m_dropTarget->firstChild()->icon());
        }
        else {
          auto* targetParent = m_dropTarget->parent();
          if (targetParent) {
            if (dragIsTool && targetParent == root()) {
              auto* newGroup = createNewGroup();
              newGroup->addChild(m_dragNode);
              newGroup->setIcon(m_dragNode->icon());
              if (m_dropPos == DropPos::Before)
                targetParent->insertChildBefore(newGroup, m_dropTarget);
              else
                targetParent->insertChildAfter(newGroup, m_dropTarget);
            }
            else {
              if (m_dropPos == DropPos::Before)
                targetParent->insertChildBefore(m_dragNode, m_dropTarget);
              else
                targetParent->insertChildAfter(m_dragNode, m_dropTarget);
              if (targetParent != root())
                targetParent->setIcon(targetParent->firstChild()->icon());
            }
          }
        }

        if (dragIsTool) {
          if (!oldParent->hasChildren()) {
            oldParent->parent()->removeChild(oldParent);
            delete oldParent;
          }
          else {
            oldParent->setIcon(oldParent->firstChild()->icon());
          }
        }

        setSelected(m_dragNode, true);
        if (auto* view = View::getView(this))
          view->updateView();
        invalidate();
      }

      m_dragCandidate = nullptr;
      m_dragNode = nullptr;
      m_dropTarget = nullptr;

      break;
    }
    case kTimerMessage: {
      if (static_cast<TimerMessage*>(msg)->timer() == &m_dragTimer) {
        m_dragTimer.stop();
        if (m_dragCandidate && hasCapture()) {
          m_dragNode = m_dragCandidate;

          gfx::PointF pt(clientChildrenBounds().origin() + gfx::PointF(border().size()));
          for (auto* node = firstNode(); node; node = node->nextInTree()) {
            if (node == m_dragCandidate)
              break;
            pt.y += nodeHeight(node);
          }
          const int eyeW = m_themeCache.openEye ? m_themeCache.openEye->size().w : 0;
          const int nodeX = eyeW + m_dragCandidate->depth() * m_themeCache.depthSpacing;
          m_dragOffset = m_dragMousePos - bounds().origin() - gfx::Point(pt.x + nodeX, pt.y);

          invalidate();
        }
        return true;
      }
      break;
    }
  }
  return Tree::onProcessMessage(msg);
}

void ToolsetTree::onPaint(PaintEvent& ev)
{
  Graphics* g = ev.graphics();

  const auto& textColors = m_themeCache.textColors;
  const Paint& textPaint = isEnabled() ? textColors.text : textColors.disabledText;
  const Paint& backgroundPaint = isEnabled() ? textColors.background :
                                               textColors.disabledBackground;
  const Paint& selectedPaint = textColors.selectedText;
  const Paint& selectedBackgroundPaint = textColors.selectedBackground;

  const int itemSpacing = m_themeCache.itemSpacing;
  const int depthSpacing = m_themeCache.depthSpacing;

  g->drawRect(g->localClipBounds(), backgroundPaint);

  gfx::PointF point(clientChildrenBounds().origin() + gfx::PointF(border().size()));
  const gfx::Rect clipBounds = g->localClipBounds();
  const auto fontHeight = font()->metrics(nullptr);
  const auto fullWidth = size().w;
  const int eyeW = m_themeCache.openEye ? m_themeCache.openEye->size().w : 0;
  const int eyeOffset = eyeW;

  for (auto* node = firstNode(); node; node = node->nextInTree()) {
    const bool draw = clipBounds.intersects(
      gfx::Rect(point.x, point.y, fullWidth, nodeHeight(node)));

    if (draw && !node->textBlob()) {
      Utf8RangeBuilder rangeBuilder(node->text().size());
      node->setTextBlob(
        TextBlob::MakeWithShaper(theme()->fontMgr(), font(), node->text(), &rangeBuilder));
    }

    const auto height = node->textBlob() ? node->textBlob()->bounds().h : fontHeight;

    if (draw) {
      const auto depth = node->depth();
      const int currentDepthSpacing = eyeOffset + depth * depthSpacing;
      const bool nodeVisible = node->isVisible() && node->parent()->isVisible();
      const gfx::Color nodeColor = nodeVisible ? textColors.text.color() :
                                                 textColors.disabledText.color();

      // Eye icon (only on hovered row)
      if (eyeW > 0 && node == m_hotNode) {
        const auto& eyeIcon = nodeVisible ? m_themeCache.openEye : m_themeCache.closedEye;
        if (eyeIcon) {
          if (coloredIcons() && nodeVisible)
            g->drawRgbaSurface(eyeIcon->bitmap(0),
                               point.x,
                               guiscaled_center(point.y, height, eyeIcon->size().h));
          else
            g->drawColoredRgbaSurface(eyeIcon->bitmap(0),
                                      nodeColor,
                                      point.x,
                                      guiscaled_center(point.y, height, eyeIcon->size().h));
        }
      }

      const auto textPoint = point + gfx::Point(currentDepthSpacing, 0);

      // Tool & Tool Groups icons
      if (node->icon()) {
        const gfx::Point iconPoint(textPoint.x - node->icon()->size().w - itemSpacing,
                                   guiscaled_center(textPoint.y, height, node->icon()->size().w));
        if (nodeVisible && coloredIcons())
          g->drawRgbaSurface(node->icon()->bitmap(0), iconPoint.x, iconPoint.y);
        else
          g->drawColoredRgbaSurface(node->icon()->bitmap(0), nodeColor, iconPoint.x, iconPoint.y);
      }

      // Text
      if (node == selected() && isEnabled()) {
        g->drawRect(
          gfx::RectF(textPoint - gfx::Point(itemSpacing / 2, itemSpacing / 2),
                     node->textBlob()->bounds().size() + gfx::SizeF(itemSpacing, itemSpacing)),
          selectedBackgroundPaint);
        g->drawTextBlob(node->textBlob(), textPoint, selectedPaint);
      }
      else {
        Paint nodeTextPaint;
        nodeTextPaint.color(nodeColor);
        g->drawTextBlob(node->textBlob(), textPoint, nodeTextPaint);
      }
    }

    point.y += height + (itemSpacing * 2);
  }

  // Drop preview
  if (m_dragNode && m_dropTarget) {
    int targetNodeY = 0;
    for (auto* node = firstNode(); node; node = node->nextInTree()) {
      if (node == m_dropTarget)
        break;
      targetNodeY += nodeHeight(node);
    }

    // Drop inside a Tool Group
    if (m_dropPos == DropPos::Inside) {
      const auto basePoint = clientChildrenBounds().origin() + gfx::PointF(border().size());
      const int lineX = eyeOffset + m_dropTarget->depth() * depthSpacing;
      const gfx::PointF tp(basePoint.x + lineX, basePoint.y + targetNodeY);
      if (m_dropTarget->textBlob()) {
        Paint fillPaint;
        fillPaint.color(selectedBackgroundPaint.color());
        fillPaint.style(Paint::Fill);
        g->drawRect(gfx::RectF(tp - gfx::PointF(itemSpacing / 2, itemSpacing / 2),
                               m_dropTarget->textBlob()->bounds().size() +
                                 gfx::SizeF(itemSpacing, itemSpacing)),
                    fillPaint);
        g->drawTextBlob(m_dropTarget->textBlob(), tp, selectedPaint);
      }
    }
    // Drop between Tools or Groups
    else {
      const int lineY = targetNodeY + (m_dropPos == DropPos::After ? nodeHeight(m_dropTarget) : 0);
      const int lineX = eyeOffset + m_dropTarget->depth() * depthSpacing;
      g->fillRect(selectedBackgroundPaint.color(),
                  gfx::Rect(lineX, lineY - 1, fullWidth - lineX, 4));
    }
  }

  // Node dragged
  if (m_dragNode) {
    const gfx::Point pos = m_dragMousePos - bounds().origin() - m_dragOffset;
    const auto dragHeight = m_dragNode->textBlob() ? m_dragNode->textBlob()->bounds().h :
                                                     fontHeight;
    if (m_dragNode->icon()) {
      const int iconX = pos.x - m_dragNode->icon()->size().w - itemSpacing;
      const int iconY = guiscaled_center(pos.y, dragHeight, m_dragNode->icon()->size().h);
      if (coloredIcons())
        g->drawRgbaSurface(m_dragNode->icon()->bitmap(0), iconX, iconY);
      else
        g->drawColoredRgbaSurface(m_dragNode->icon()->bitmap(0),
                                  textColors.text.color(),
                                  iconX,
                                  iconY);
    }
    if (m_dragNode->textBlob())
      g->drawTextBlob(m_dragNode->textBlob(), gfx::PointF(pos), textPaint);
  }
}

void ToolsetTree::onInitTheme(InitThemeEvent& ev)
{
  Tree::onInitTheme(ev);

  auto* theme = SkinTheme::get(this);
  ASSERT(theme);
  if (!theme)
    return;
  const auto iconPart = theme->parts.iconTreeCollapse();

  m_themeCache.openEye = theme->parts.timelineOpenEyeNormal();
  m_themeCache.closedEye = theme->parts.timelineClosedEyeNormal();
  m_themeCache.itemSpacing = theme->dimensions.treeItemSpacing();
  m_themeCache.rowHeight = font()->metrics(nullptr) + (m_themeCache.itemSpacing * 2);
  m_themeCache.textColors = theme->getTextColors(this);
  m_themeCache.depthSpacing = iconPart ? iconPart->size().w + m_themeCache.itemSpacing * 6 :
                                         m_themeCache.itemSpacing * 6;
}

void ToolsetTree::onSizeHint(SizeHintEvent& ev)
{
  Tree::onSizeHint(ev);
  const int eyeW = m_themeCache.openEye ? m_themeCache.openEye->size().w : 0;
  const int margin = eyeW;
  ev.setSizeHint(ev.sizeHint() + gfx::Size(margin, 0));
}

void ToolsetTree::removeGroupIfEmpty(TreeNode* group)
{
  if (!group->hasChildren()) {
    group->parent()->removeChild(group);
    delete group;
  }
  else {
    group->setIcon(group->firstChild()->icon());
  }
}

void ToolsetTree::showPopup()
{
  auto* node = selected();
  if (!node)
    return;

  const bool isGroup = (node->parent() == root());

  auto* group = node->parent();
  const bool canMoveUp = isGroup ? node->prev() != nullptr : (node->prev() || group->prev());
  const bool canMoveDown = isGroup ? node->next() != nullptr : (node->next() || group->next());

  Menu menu;
  MenuItem moveUp(Strings::toolset_tree_move_up());
  MenuItem moveDown(Strings::toolset_tree_move_down());
  MenuSeparator sep1;
  MenuItem rename(Strings::toolset_tree_rename());
  MenuItem newGroup(isGroup ? Strings::toolset_tree_new_group() :
                              Strings::toolset_tree_move_to_new_group());
  MenuSeparator sep2;
  MenuItem del(Strings::toolset_tree_delete());

  moveUp.setEnabled(canMoveUp);
  moveDown.setEnabled(canMoveDown);
  rename.setEnabled(isGroup);

  menu.addChild(&moveUp);
  menu.addChild(&moveDown);
  menu.addChild(&sep1);
  menu.addChild(&rename);
  menu.addChild(&newGroup);
  menu.addChild(&sep2);
  menu.addChild(&del);

  for (auto* item : menu.children())
    item->processMnemonicFromText();

  moveUp.Click.connect([this, node, isGroup] {
    auto* prev = node->prev();
    if (isGroup) {
      ASSERT(prev);
      root()->removeChild(node);
      root()->insertChildBefore(node, prev);
    }
    else if (prev) {
      auto* group = node->parent();
      group->removeChild(node);
      group->insertChildBefore(node, prev);
      group->setIcon(group->firstChild()->icon());
    }
    else {
      auto* group = node->parent();
      ASSERT(group->prev());
      auto* prevGroup = group->prev();
      group->removeChild(node);
      prevGroup->addChild(node);
      removeGroupIfEmpty(group);
      prevGroup->setIcon(prevGroup->firstChild()->icon());
    }
    setSelected(node, true);
    if (auto* view = View::getView(this))
      view->updateView();
    invalidate();
  });

  moveDown.Click.connect([this, node, isGroup] {
    auto* next = node->next();
    if (isGroup) {
      ASSERT(next);
      root()->removeChild(node);
      root()->insertChildAfter(node, next);
    }
    else if (next) {
      auto* group = node->parent();
      group->removeChild(node);
      group->insertChildAfter(node, next);
      group->setIcon(group->firstChild()->icon());
    }
    else {
      auto* group = node->parent();
      ASSERT(group->next());
      auto* nextGroup = group->next();
      group->removeChild(node);
      if (nextGroup->hasChildren())
        nextGroup->insertChildBefore(node, nextGroup->firstChild());
      else
        nextGroup->addChild(node);
      removeGroupIfEmpty(group);
      nextGroup->setIcon(nextGroup->firstChild()->icon());
    }
    setSelected(node, true);
    if (auto* view = View::getView(this))
      view->updateView();
    invalidate();
  });

  newGroup.Click.connect([this, node, isGroup] {
    auto* group = node->parent();
    auto* newGrp = createNewGroup();

    if (isGroup) {
      root()->insertChildAfter(newGrp, node);
    }
    else {
      group->removeChild(node);
      newGrp->addChild(node);
      newGrp->setIcon(node->icon());
      root()->insertChildAfter(newGrp, group);

      removeGroupIfEmpty(group);
    }

    setSelected(isGroup ? newGrp : node, true);
    if (auto* view = View::getView(this))
      view->updateView();
    invalidate();
  });

  rename.Click.connect([this, node] { startRename(node); });

  del.Click.connect([this, node, isGroup] {
    TreeNode* nextSel = nullptr;

    if (isGroup) {
      nextSel = node->next();
      if (!nextSel)
        nextSel = node->prev();
      root()->removeChild(node);
      delete node;
    }
    else {
      auto* group = node->parent();
      auto* nextNode = node->next();
      auto* prevNode = node->prev();

      group->removeChild(node);
      delete node;

      if (!group->hasChildren()) {
        nextSel = group->next();
        if (!nextSel)
          nextSel = group->prev();
      }
      else {
        nextSel = nextNode ? nextNode : prevNode;
      }
      removeGroupIfEmpty(group);
    }

    setSelected(nextSel, true);
    if (auto* view = View::getView(this))
      view->updateView();
    invalidate();
  });

  menu.showPopup(mousePosInDisplay(), display());
}

} // namespace app
