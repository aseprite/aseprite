// Aseprite
// Copyright (C) 2019-present  Igara Studio S.A.
//
// This program is distributed under the terms of
// the End-User License Agreement for Aseprite.

#ifdef HAVE_CONFIG_H
  #include "config.h"
#endif

#include "app/ui/filename_field.h"

#include "app/app.h"
#include "app/i18n/strings.h"
#include "app/pref/preferences.h"
#include "app/recent_files.h"
#include "app/ui/skin/skin_theme.h"
#include "base/fs.h"
#include "ui/box.h"
#include "ui/button.h"
#include "ui/entry.h"
#include "ui/menu.h"
#include "ui/message.h"

namespace app {

using namespace ui;

FilenameField::FilenameButtons::FilenameButtons(const Type type)
  : ButtonSet(2, (type == EntryAndButton))
  , m_type(type)
{
  auto* theme = skin::SkinTheme::get(this);
  if (m_type == EntryAndButton)
    addItem(theme->parts.folderIconSmall(), theme->styles.palButton());
  else {
    addItem(Strings::select_file_text());
  }
  addItem(theme->parts.listView(), theme->styles.palButton(), ui::VERTICAL);

  setMinSize(gfx::Size(0, theme->dimensions.colorBarButtonsHeight()));
}

void FilenameField::FilenameButtons::onInitTheme(ui::InitThemeEvent& ev)
{
  ButtonSet::onInitTheme(ev);

  auto* theme = skin::SkinTheme::get(this);
  if (m_type == EntryAndButton)
    getItem(0)->setIcon(theme->parts.folderIconSmall());
  getItem(1)->setIcon(theme->parts.listView());
}

FilenameField::FilenameField(const Type type, const std::string& pathAndFilename)
  : m_entry(type == EntryAndButton ? new ui::Entry(1024, "") : nullptr)
  , m_buttons(type)
  , m_askOverwrite(true)
{
  m_pathBase = std::string();
  m_editFullPath = Preferences::instance().general.editFullPath();
  setFocusStop(true);
  if (m_entry) {
    m_entry->setExpansive(true);
    addChild(m_entry);
  }
  else {
    m_buttons.setExpansive(true);
  }
  addChild(&m_buttons);

  setFilename(pathAndFilename);

  if (m_entry)
    m_entry->Change.connect([this] { setFilename(updatedFilename()); });

  m_buttons.ItemChange.connect([this](ButtonSet::Item* item) {
    int i = m_buttons.selectedItem();
    m_buttons.setSelectedItem(nullptr);
    switch (i) {
      case 0: onBrowse(); break;
      case 1: onPopupMenu(); break;
    }
  });
  initTheme();

  m_editFullPathChangeConn = Preferences::instance().general.editFullPath.AfterChange.connect(
    [this] { onSetEditFullPath(); });
}

std::string FilenameField::fullFilename() const
{
  return base::join_path(m_path, m_file);
}

std::string FilenameField::displayedFilename() const
{
  return (m_editFullPath ? fullFilename() : filename());
}

std::string FilenameField::updatedFilename() const
{
  std::string result;
  if (!m_entry)
    result = (m_buttons.text().empty() ? m_path : fullFilename());
  else
    result = (m_editFullPath ? m_entry->text() : base::join_path(m_path, m_entry->text()));

  return result;
}

void FilenameField::setEditFullPath(const bool on)
{
  const std::string& fn = updatedFilename();
  m_editFullPath = on;
  setFilename(fn);

  if (Preferences::instance().general.editFullPath() != m_editFullPath)
    Preferences::instance().general.editFullPath(m_editFullPath);
}

void FilenameField::onSetEditFullPath()
{
  const bool on = Preferences::instance().general.editFullPath();
  if (on != m_editFullPath)
    setEditFullPath(on);
}

void FilenameField::onBrowse()
{
  const std::string fn = SelectOutputFile();
  if (!fn.empty()) {
    setFilename(fn);
    m_askOverwrite = false; // Already asked in file selector
  }
}

void FilenameField::onPopupMenu()
{
  const gfx::Rect bounds = m_buttons.bounds();

  ui::Menu menu;
  ui::MenuItem choose(Strings::select_file_choose());
  ui::MenuItem relative(Strings::select_file_relative_path(m_pathBase));
  ui::MenuItem absolute(Strings::select_file_absolute_path());
  relative.setSelected(!m_editFullPath);
  absolute.setSelected(m_editFullPath);
  menu.addChild(&choose);
  menu.addChild(new ui::MenuSeparator());
  menu.addChild(&relative);
  menu.addChild(&absolute);

  if (auto* recent = App::instance()->recentFiles()) {
    addFoldersToMenu(&menu, recent->pinnedFolders(), Strings::file_selector_pinned_folders());
    addFoldersToMenu(&menu, recent->recentFolders(), Strings::file_selector_recent_folders());
  }

  choose.Click.connect([this] { onBrowse(); });
  relative.Click.connect([this] { setEditFullPath(false); });
  absolute.Click.connect([this] { setEditFullPath(true); });

  menu.showPopup(gfx::Point(bounds.x, bounds.y2()), display());
}

void FilenameField::addFoldersToMenu(ui::Menu* menu,
                                     const base::paths& folders,
                                     const std::string& separatorTitle)
{
  if (folders.empty())
    return;

  menu->addChild(new ui::Separator(separatorTitle, ui::HORIZONTAL));
  for (const std::string& folder : folders) {
    MenuItem* folderItem = new MenuItem(folder);
    folderItem->Click.connect(
      [this, folder] { setFilename(base::join_path(folder, base::get_file_name(m_file))); });
    menu->addChild(folderItem);
  }
}

void FilenameField::setFilename(const std::string& pathAndFilename)
{
  const std::string spritePath = base::get_file_path(m_docFilename);
  if (m_editFullPath || spritePath.empty()) {
    m_path = base::get_file_path(pathAndFilename);
    m_file = base::get_file_name(pathAndFilename);
  }
  else {
    m_path = base::get_file_path(m_docFilename);
    m_file = base::get_relative_path(pathAndFilename, base::get_file_path(m_docFilename));

    // Cannot find a relative path (e.g. we selected other drive)
    if (m_file == pathAndFilename) {
      m_path = base::get_file_path(pathAndFilename);
      m_file = base::get_file_name(pathAndFilename);
    }
  }

  if (m_editFullPath)
    m_path = base::get_absolute_path(m_path);

  m_pathBase = (spritePath.empty() ? m_path : spritePath);
  updateWidgets();
}

bool FilenameField::onProcessMessage(ui::Message* msg)
{
  switch (msg->type()) {
    case ui::kFocusEnterMessage:
      if (manager()->getFocus() == this) {
        if (m_entry)
          m_entry->requestFocus();
        else
          m_buttons.requestFocus();
      }
      break;
  }
  return HBox::onProcessMessage(msg);
}

void FilenameField::onInitTheme(ui::InitThemeEvent& ev)
{
  HBox::onInitTheme(ev);
  setChildSpacing(0);
}

void FilenameField::onUpdateText()
{
  setEditFullPath(m_editFullPath);
}

void FilenameField::updateWidgets()
{
  if (m_entry)
    m_entry->setText(displayedFilename());
  else if (m_file.empty())
    m_buttons.getItem(0)->setText(Strings::select_file_text());
  else
    m_buttons.getItem(0)->setText(displayedFilename());

  Change();
}

} // namespace app
