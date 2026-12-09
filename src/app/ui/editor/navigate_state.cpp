// Aseprite
// Copyright (C) 2022-present  Igara Studio S.A.
// Copyright (C) 2001-2016  David Capello
//
// This program is distributed under the terms of
// the End-User License Agreement for Aseprite.

#ifdef HAVE_CONFIG_H
  #include "config.h"
#endif

#include "app/ui/editor/navigate_state.h"

#include "app/tools/ink.h"
#include "app/ui/editor/editor.h"
#include "app/ui/editor/scrolling_state.h"
#include "ui/message.h"

namespace app {

using namespace ui;

NavigateState::NavigateState()
{
}

bool NavigateState::onMouseDown(Editor* editor, MouseMessage* msg)
{
  if (editor->hasCapture())
    return true;

  // Start scroll (middle click) or zoom loop (if the zoom tool is selected)
  if (editor->checkForScroll(msg) || editor->checkForZoom(msg))
    return true;

  // Start scroll loop anyway
  editor->startScrollingState(msg);
  return true;
}

bool NavigateState::onMouseUp(Editor* editor, MouseMessage* msg)
{
  editor->releaseMouse();
  return true;
}

bool NavigateState::onMouseMove(Editor* editor, MouseMessage* msg)
{
  editor->updateStatusBar();
  return true;
}

bool NavigateState::onKeyDown(Editor* editor, KeyMessage* msg)
{
  return false;
}

bool NavigateState::onKeyUp(Editor* editor, KeyMessage* msg)
{
  return false;
}

void NavigateState::disableQuickTool() const
{
  // Do nothing, as this state is used for the preview, creating a new
  // navigate state disabling the quick tool here will break the
  // Alt+click to use the eyedropper between editors when the Preview
  // window is visible.
}

} // namespace app
