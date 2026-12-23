// Aseprite
// Copyright (C) 2019-present  Igara Studio S.A.
//
// This program is distributed under the terms of
// the End-User License Agreement for Aseprite.

#ifndef APP_UI_FILENAME_FIELD_H_INCLUDED
#define APP_UI_FILENAME_FIELD_H_INCLUDED
#pragma once

#include "app/ui/button_set.h"
#include "base/paths.h"
#include "obs/connection.h"
#include "obs/signal.h"
#include "ui/box.h"
#include "ui/entry.h"

#include <string>

namespace ui {
class Menu;
}

namespace app {

class FilenameField : public ui::HBox {
public:
  enum Type { EntryAndButton, ButtonOnly };

  FilenameField(Type type, const std::string& pathAndFilename);

  std::string filepath() const { return m_path; }
  std::string filename() const { return m_file; }
  std::string fullFilename() const;
  std::string displayedFilename() const;
  bool askOverwrite() const { return m_askOverwrite; }
  void setFilename(const std::string& pathAndFilename);
  void setFilenameQuiet(const std::string& fn) { m_file = fn; }
  void setDocFilename(const std::string& fn) { m_docFilename = fn; }
  void setAskOverwrite(const bool on) { m_askOverwrite = on; }
  void setReadOnly(bool readOnly)
  {
    m_entry->setReadOnly(readOnly);
    m_buttons.setEnabled(!readOnly);
  }
  bool isReadOnly() const { return m_entry->isReadOnly(); }
  void setPlaceholder(const std::string& placeholder) { m_entry->setPlaceholder(placeholder); }
  void onUpdateText();

  obs::signal<std::string()> SelectOutputFile;
  obs::signal<void()> Change;

protected:
  bool onProcessMessage(ui::Message* msg) override;
  void onInitTheme(ui::InitThemeEvent& ev) override;
  void onSetEditFullPath();

private:
  class FilenameButtons : public ButtonSet {
  public:
    FilenameButtons(Type type);

  protected:
    void onInitTheme(ui::InitThemeEvent& ev) override;

  private:
    Type m_type;
  };

  void setEditFullPath(const bool on);
  void updateWidgets();
  void onBrowse();
  void onPopupMenu();
  std::string updatedFilename() const;
  void addFoldersToMenu(ui::Menu* menu,
                        const base::paths& folders,
                        const std::string& separatorTitle);

  std::string m_path;
  std::string m_pathBase;
  std::string m_file;
  std::string m_docFilename;
  ui::Entry* m_entry;
  FilenameButtons m_buttons;
  bool m_editFullPath;
  bool m_askOverwrite;

  obs::scoped_connection m_editFullPathChangeConn;
};

} // namespace app

#endif
