// Aseprite
// Copyright (C) 2018-present  Igara Studio S.A.
// Copyright (C) 2001-2018  David Capello
//
// This program is distributed under the terms of
// the End-User License Agreement for Aseprite.

#ifdef HAVE_CONFIG_H
  #include "config.h"
#endif

#include "app/app.h"
#include "app/cmd/set_grid_bounds.h"
#include "app/commands/command.h"
#include "app/console.h"
#include "app/context.h"
#include "app/context_access.h"
#include "app/crash/data_recovery.h"
#include "app/extensions.h"
#include "app/file/file.h"
#include "app/file_selector.h"
#include "app/fonts/font_data.h"
#include "app/fonts/fonts.h"
#include "app/i18n/strings.h"
#include "app/ini_file.h"
#include "app/launcher.h"
#include "app/match_words.h"
#include "app/modules/gui.h"
#include "app/pref/preferences.h"
#include "app/recent_files.h"
#include "app/resource_finder.h"
#include "app/script/about_extension_window.h"
#include "app/tools/tool_box.h"
#include "app/tools/tool_group.h"
#include "app/tx.h"
#include "app/ui/best_fit_criteria_selector.h"
#include "app/ui/color_button.h"
#include "app/ui/layout_selector.h"
#include "app/ui/main_window.h"
#include "app/ui/pref_widget.h"
#include "app/ui/rgbmap_algorithm_selector.h"
#include "app/ui/sampling_selector.h"
#include "app/ui/separator_in_view.h"
#include "app/ui/skin/skin_theme.h"
#include "app/ui/toolbar.h"
#include "app/ui/toolset_tree.h"
#include "app/ui_context.h"
#include "base/convert_to.h"
#include "base/fs.h"
#include "base/string.h"
#include "base/version.h"
#include "fmt/format.h"
#include "os/system.h"
#include "os/window.h"
#include "render/render.h"
#include "ui/ui.h"

#if LAF_WINDOWS
  #include "app/win/file_associations.h"
  #include "app/win/thumbnails.h"
#endif

#if ENABLE_SENTRY
  #include "app/sentry_wrapper.h"
#endif

#ifdef ENABLE_SCRIPTING
  #include "app/script/engine.h"
  #include "app/script/permission_storage.h"
#endif

#include "options.xml.h"

namespace app {

namespace {

const char* kSectionGeneralId = "section_general";
const char* kSectionToolsetId = "section_toolset";
const char* kSectionBgId = "section_bg";
const char* kSectionGridId = "section_grid";
const char* kSectionThemeId = "section_theme";
const char* kSectionExtensionsId = "section_extensions";
const char* kSectionSecurityId = "section_security";
const char* kSectionTabletId = "section_tablet";
const char* kSectionFileExplorerId = "section_file_explorer";

const char* kInfiniteSymbol = "\xE2\x88\x9E"; // Infinite symbol (UTF-8)

app::gen::ColorProfileBehavior filesWithCsMap[] = {
  app::gen::ColorProfileBehavior::DISABLE, app::gen::ColorProfileBehavior::EMBEDDED,
  app::gen::ColorProfileBehavior::CONVERT, app::gen::ColorProfileBehavior::ASSIGN,
  app::gen::ColorProfileBehavior::ASK,
};

app::gen::ColorProfileBehavior missingCsMap[] = {
  app::gen::ColorProfileBehavior::DISABLE,
  app::gen::ColorProfileBehavior::ASSIGN,
  app::gen::ColorProfileBehavior::ASK,
};

// This property generates a lower case version of the widget's text, and a space-separated lower
// case list of words. It includes any tooltips attached to the widget and for ComboBoxes it
// combines all of the item text. This helps the preference search not have to repeatedly do all of
// these string operations when the user is typing.
//
// When the UI language changes, these properties are removed so they may be generated again.
class SearchTextProperty : public ui::Property {
public:
  static constexpr const char* Name = "SearchText";

  SearchTextProperty(ui::Widget* widget, ui::TooltipManager* tooltipManager) : ui::Property(Name)
  {
    m_text = widget->text();

    if (widget->type() == ui::kComboBoxWidget) {
      auto* comboBox = static_cast<ui::ComboBox*>(widget);

      for (int i = 0; i < comboBox->getItemCount(); i++)
        m_text += " " + comboBox->getItemText(i);

      // Handle the special combobox tooltip case, where they're attached to the entry widget.
      if (const auto& comboTooltip = tooltipManager->getTooltipFor(comboBox->getEntryWidget());
          !comboTooltip.empty())
        m_text += " " + comboTooltip;
    }
    else if (widget->type() == ui::kTreeWidget) {
      auto* tree = static_cast<Tree*>(widget);

      for (const TreeNode* node = tree->root(); node; node = node->nextInTree()) {
        m_text += " ";
        m_text += node->text();
      }
    }
    else if (const auto& tooltip = tooltipManager->getTooltipFor(widget); !tooltip.empty())
      m_text += " " + tooltip;

    m_text = base::string_to_lower(m_text);

    base::split_string(m_text, m_textWords, " ");
  }

  const std::string& text() const { return m_text; }

  const std::vector<std::string>& textWords() const { return m_textWords; }

private:
  std::string m_text;
  std::vector<std::string> m_textWords;
};

class ExtensionCategorySeparator : public SeparatorInView {
public:
  ExtensionCategorySeparator(const Extension::Category category, const std::string& text)
    : SeparatorInView(text, ui::HORIZONTAL)
    , m_category(category)
  {
    InitTheme.connect([this] {
      auto b = this->border();
      b.top(2 * b.top());
      b.bottom(2 * b.bottom());
      this->setBorder(b);
    });
  }
  Extension::Category category() const { return m_category; }

private:
  Extension::Category m_category;
};

} // anonymous namespace

using namespace ui;

class OptionsWindow : public app::gen::Options {
  class ColorSpaceItem : public ListItem {
  public:
    ColorSpaceItem(const os::ColorSpaceRef& cs) : ListItem(cs->gfxColorSpace()->name()), m_cs(cs) {}
    os::ColorSpaceRef cs() const { return m_cs; }

  private:
    os::ColorSpaceRef m_cs;
  };

  class ThemeItem : public ListItem {
  public:
    ThemeItem(const std::string& id,
              const std::string& path,
              const std::string& displayName = std::string(),
              const std::string& variant = std::string())
      : ListItem(createLabel(path, id, displayName, variant))
      , m_path(path)
      , m_name(id)
    {
    }

    const std::string& themePath() const { return m_path; }
    const std::string& themeName() const { return m_name; }

    void openFolder() const { app::launcher::open_folder(m_path); }

    bool canSelect() const { return !m_name.empty(); }

  private:
    static std::string createLabel(const std::string& path,
                                   const std::string& id,
                                   const std::string& displayName,
                                   const std::string& variant)
    {
      if (displayName.empty()) {
        if (id.empty())
          return fmt::format("-- {} --", path);
        else
          return id;
      }
      else if (id == displayName) {
        if (variant.empty())
          return id;
        else
          return fmt::format("{} - {}", id, variant);
      }
      else {
        if (variant.empty())
          return displayName;
        else
          return fmt::format("{} - {}", displayName, variant);
      }
    }

    std::string m_path;
    std::string m_name;
  };

  class LangItem : public ListItem {
  public:
    LangItem(const LangInfo& langInfo)
      : ListItem(fmt::format("{} ({})", langInfo.displayName, langInfo.id))
      , m_langInfo(langInfo)
    {
    }
    const std::string& langId() const { return m_langInfo.id; }

  private:
    LangInfo m_langInfo;
  };

  class ExtensionItem : public ListItem {
  public:
    ExtensionItem(Extension* extension) : ListItem(extension->displayName()), m_extension(extension)
    {
      setEnabled(extension->isEnabled());
    }

    Extension* extension() { return m_extension; }

    Extension::Category category() const
    {
      ASSERT(m_extension);
      return m_extension->category();
    }

    bool isEnabled() const
    {
      ASSERT(m_extension);
      return m_extension->isEnabled();
    }

    bool isInstalled() const
    {
      ASSERT(m_extension);
      return m_extension->isInstalled();
    }

    bool canBeDisabled() const
    {
      ASSERT(m_extension);
      return m_extension->canBeDisabled();
    }

    bool canBeUninstalled() const
    {
      ASSERT(m_extension);
      return m_extension->canBeUninstalled();
    }

    void enable(bool state)
    {
      ASSERT(m_extension);
      App::instance()->extensions().enableExtension(m_extension, state);
      setEnabled(m_extension->isEnabled());
    }

    void uninstall()
    {
      ASSERT(m_extension);
      ASSERT(canBeUninstalled());
      App::instance()->extensions().uninstallExtension(m_extension, DeletePluginPref::Yes);
      m_extension = nullptr;
    }

    void openAbout() const
    {
      ASSERT(m_extension);
      AboutExtensionWindow::show(m_extension);
    }

  private:
    Extension* m_extension;
  };

  class ThemeVariantItem : public ButtonSet::Item {
  public:
    ThemeVariantItem(OptionsWindow* options, const std::string& id, const std::string& variant)
      : m_options(options)
      , m_themeId(id)
    {
      setText(variant);
    }

  private:
    void onClick() override
    {
      m_options->setUITheme(m_themeId,
                            false,  // Don't adjust scale
                            false); // Don't recreate variants
    }
    OptionsWindow* m_options;
    std::string m_themeId;
  };

  class ThemeVariantComboItem : public ListItem {
  public:
    ThemeVariantComboItem(const std::string& id, const std::string& variant) : m_themeId(id)
    {
      setText(variant);
    }

    const std::string& themeId() { return m_themeId; }

  private:
    std::string m_themeId;
  };

public:
  OptionsWindow(Context* context, int& curSection)
    : m_system(os::System::instance())
    , m_context(context)
    , m_pref(Preferences::instance())
    , m_globPref(m_pref.document(nullptr))
    , m_docPref(m_pref.document(context->activeDocument()))
    , m_curPref(&m_docPref)
    , m_curSection(curSection)
    , m_restoreThisTheme(m_pref.theme.selected())
    , m_restoreScreenScaling(m_pref.general.screenScale())
    , m_restoreUIScaling(m_pref.general.uiScale())
  {
    sectionListbox()->Change.connect([this] { onChangeSection(); });

    // Theme variants/fonts.
    fillThemeVariants();
    fillThemeFonts();
    updateFontPreviews();

    // Language change
    language()->Change.connect([this] { onLanguageChange(); });
    fontWarning()->Click.connect([this] {
      for (auto item : sectionListbox()->children()) {
        if (static_cast<ListItem*>(item)->getValue() == kSectionThemeId) {
          sectionListbox()->selectChild(item);
          break;
        }
      }
    });

    // Recent files
    clearRecentFiles()->Click.connect([this] { onClearRecentFiles(); });

    // Template item for active display color profiles
    m_templateTextForDisplayCS = windowCs()->getItem(2)->text();
    windowCs()->deleteItem(2);

    // Color profiles
    resetColorManagement()->Click.connect([this] { onResetColorManagement(); });
    colorManagement()->Click.connect([this] { onColorManagement(); });
    {
      m_system->listColorSpaces(m_colorSpaces);
      for (auto& cs : m_colorSpaces) {
        if (cs->gfxColorSpace()->type() != gfx::ColorSpace::None)
          workingRgbCs()->addItem(new ColorSpaceItem(cs));
      }
    }

    // Alerts
    resetAlerts()->Click.connect([this] { onResetAlerts(); });

    // Cursor
    cursorColorType()->Change.connect([this] { onCursorColorType(); });
    nativeCursor()->Click.connect([this] { onNativeCursorChange(); });

    // Dialogs
    showAsepriteFileDialog()->Click.connect(
      [this] { nativeFileDialog()->setSelected(!showAsepriteFileDialog()->isSelected()); });
    nativeFileDialog()->Click.connect(
      [this] { showAsepriteFileDialog()->setSelected(!nativeFileDialog()->isSelected()); });

    // Grid
    gridW()->Leave.connect([this] {
      // Prevent entering a width lesser than 1
      if (gridW()->textInt() <= 0)
        gridW()->setText("1");
    });
    gridH()->Leave.connect([this] {
      // Prevent entering a height lesser than 1
      if (gridH()->textInt() <= 0)
        gridH()->setText("1");
    });

    // Timeline
    resetTimelineSel()->Click.connect([this] { onResetTimelineSel(); });

    // Toolset
    toolsetReset()->Click.connect([this] { onResetToolset(); });

    // Others
    enableDataRecovery()->Click.connect([this]() {
      const bool state = enableDataRecovery()->isSelected();
      keepEditedSpriteData()->setEnabled(state);
      keepEditedSpriteData()->setSelected(state);
      keepEditedSpriteDataFor()->setEnabled(state);
    });

    rgbmapAlgorithmPlaceholder()->addChild(&m_rgbmapAlgorithmSelector);
    m_rgbmapAlgorithmSelector.setExpansive(true);

    bestFitCriteriaPlaceholder()->addChild(&m_bestFitCriteriaSelector);
    m_bestFitCriteriaSelector.setExpansive(true);

    // Scope
    bgScope()->addItem(Strings::options_bg_for_new_docs());
    gridScope()->addItem(Strings::options_grid_for_new_docs());
    if (context->activeDocument()) {
      bgScope()->addItem(Strings::options_bg_for_active_doc());
      bgScope()->setSelectedItemIndex(1);
      bgScope()->Change.connect([this] { onChangeBgScope(); });

      gridScope()->addItem(Strings::options_grid_for_active_doc());
      gridScope()->setSelectedItemIndex(1);
      gridScope()->Change.connect([this] { onChangeGridScope(); });
    }

    uiWindows()->ItemChange.connect(
      [this]() { multipleWindows()->setSelected(uiWindows()->selectedItem() == 1); });
    multipleWindows()->Click.connect(
      [this]() { uiWindows()->setSelectedItem(multipleWindows()->isSelected() ? 1 : 0); });

    if (!App::instance()->isDevMode() ||
        !m_system->hasCapability(os::Capabilities::GpuAccelerationSwitch)) {
      gpuAcceleration()->setVisible(false);
    }

    // If the platform does support native menus, we show the option,
    // in other case, the option doesn't make sense for this platform.
    if (!m_system->menus())
      showMenuBar()->setVisible(false);

    // Editor sampling
    samplingPlaceholder()->addChild(
      m_samplingSelector = new SamplingSelector(SamplingSelector::Behavior::ChangeOnSave));

    // Right-click
    static_assert(int(app::gen::RightClickMode::PAINT_BGCOLOR) == 0, "");
    static_assert(int(app::gen::RightClickMode::PICK_FGCOLOR) == 1, "");
    static_assert(int(app::gen::RightClickMode::ERASE) == 2, "");
    static_assert(int(app::gen::RightClickMode::SCROLL) == 3, "");
    static_assert(int(app::gen::RightClickMode::RECTANGULAR_MARQUEE) == 4, "");
    static_assert(int(app::gen::RightClickMode::LASSO) == 5, "");
    static_assert(int(app::gen::RightClickMode::SELECT_LAYER_AND_MOVE) == 6, "");

    rightClickBehavior()->addItem(Strings::options_right_click_paint_bgcolor());
    rightClickBehavior()->addItem(Strings::options_right_click_pick_fgcolor());
    rightClickBehavior()->addItem(Strings::options_right_click_erase());
    rightClickBehavior()->addItem(Strings::options_right_click_scroll());
    rightClickBehavior()->addItem(Strings::options_right_click_rectangular_marquee());
    rightClickBehavior()->addItem(Strings::options_right_click_lasso());
    rightClickBehavior()->addItem(Strings::options_right_click_select_layer_and_move());

#ifndef __APPLE__ // Zoom sliding two fingers option only on macOS
    slideZoom()->setVisible(false);
#endif

    // Checkered background size
    static_assert(int(app::gen::BgType::CHECKERED_16x16) == 0, "");
    static_assert(int(app::gen::BgType::CHECKERED_1x1) == 4, "");
    static_assert(int(app::gen::BgType::CHECKERED_CUSTOM) == 5, "");
    checkeredBgSize()->addItem("16x16");
    checkeredBgSize()->addItem("8x8");
    checkeredBgSize()->addItem("4x4");
    checkeredBgSize()->addItem("2x2");
    checkeredBgSize()->addItem("1x1");
    checkeredBgSize()->addItem(Strings::options_bg_custom_size());
    checkeredBgSize()->Change.connect([this] { onCheckeredBgSizeChange(); });

    // Reset buttons
    resetBg()->Click.connect([this] { onResetBg(); });
    resetGrid()->Click.connect([this] { onResetGrid(); });

    // Links
    locateFile()->Click.connect([this] { onLocateConfigFile(); });
    if (!App::instance()->memoryDumpFilename().empty())
      locateCrashFolder()->Click.connect([this] { onLocateCrashFolder(); });
    else
      locateCrashFolder()->setVisible(false);

    // Share crashdb
#if ENABLE_SENTRY
    shareCrashdb()->setSelected(Sentry::consentGiven());
#else
    shareCrashdb()->setVisible(false);
#endif

    // Undo preferences
    limitUndo()->Click.connect([this] { onLimitUndoCheck(); });

    // Theme Custom Font
    customThemeFont()->Click.connect([this] {
      auto* theme = skin::SkinTheme::get(this);
      onSwitchCustomFontCheckBox(customThemeFont(), themeFont(), theme->getDefaultFontInfo());
    });
    customMiniFont()->Click.connect([this] {
      auto* theme = skin::SkinTheme::get(this);
      onSwitchCustomFontCheckBox(customMiniFont(), themeMiniFont(), theme->getMiniFontInfo());
    });
    themeFont()->FontChange.connect([this] { updateFontPreviews(); });
    themeMiniFont()->FontChange.connect([this] { updateFontPreviews(); });

    // Theme buttons
    themeList()->Change.connect([this] { onThemeChange(); });
    themeList()->DoubleClickItem.connect([this] { onSelectTheme(); });
    selectTheme()->Click.connect([this] { onSelectTheme(); });
    openThemeFolder()->Click.connect([this] { onOpenThemeFolder(); });

    // Extensions buttons
    extensionsList()->Change.connect([this] { onExtensionChange(); });
    extensionsList()->DoubleClickItem.connect([this] { onSelectExtension(); });
    addExtension()->Click.connect([this] { onAddExtension(); });
    disableExtension()->Click.connect([this] { onDisableExtension(); });
    uninstallExtension()->Click.connect([this] { onUninstallExtension(); });
    openExtensionAbout()->Click.connect([this] { onOpenExtensionAbout(); });

    // Permissions
#ifdef ENABLE_SCRIPTING
    permissionsTree()->Change.connect([this] { onPermissionsChange(); });
    permissionsTree()->RightClickItem.connect([this] { onPermissionsRightClickItem(); });
    allowDenyPermission()->ItemChange.connect([this](ButtonSet::Item*) {
      onAllowDenyPermission(allowDenyPermission()->selectedItem() == 0);
    });
    revokePermission()->Click.connect([this] { onRevokePermission(); });
    revokeAllPermissions()->Click.connect([this] { onRevokeAllPermissions(); });
#else
    for (auto* item : sectionListbox()->children()) {
      if (auto* listItem = dynamic_cast<ListItem*>(item)) {
        if (listItem->getValue() == kSectionSecurityId) {
          listItem->setVisible(false);
          break;
        }
      }
    }
#endif

    // Aseprite Format preferences
    celFormat()->Change.connect([this] { onCelFormatChange(); });

#if LAF_WINDOWS
    // Show Tablet section on Windows
    tabletApiWindowsPointer()->Click.connect([this] { onTabletAPIChange(); });
    tabletApiWintabSystem()->Click.connect([this] { onTabletAPIChange(); });
    tabletApiWintabDirect()->Click.connect([this] { onTabletAPIChange(); });

    // File Explorer preferences
    std::string dll_name = win::get_thumbnailer_dll();
    if (dll_name.empty()) {
      winDisplayThumbnail()->setEnabled(false);
      winDisplayThumbnail()->setText(
        Strings::options_thumbnailer_dll_not_found(win::kAsepriteThumbnailerDllName));
      winDisplayLittleIcon()->setVisible(false);
    }
    else {
      win::ThumbnailsOption opts = windowsFileExplorerThumbnailsOptionsFromRegistry();
      winDisplayThumbnail()->setSelected(opts.enabled);
      winDisplayLittleIcon()->setVisible(opts.enabled);
      winDisplayLittleIcon()->setSelected(opts.overlay);
      winDisplayThumbnail()->Click.connect([this] {
        winDisplayLittleIcon()->setVisible(winDisplayThumbnail()->isSelected());
        checkIfExplorerProcNeedsRestart();
      });
      winDisplayLittleIcon()->Click.connect([this] { checkIfExplorerProcNeedsRestart(); });
    }
    // File Explorer file type associations
    fillExtensionsCombobox(winFileTypeToAssociate(), "aseprite");
    winAssociateFileType()->Click.connect([this] { onAssociateFileType(); });
#else // For macOS and Linux
    {
      // Hide the "section_tablet" and "section_file_explorer" items
      // which are only for Windows at the moment.
      for (auto item : sectionListbox()->children()) {
        if (auto* listItem = dynamic_cast<ListItem*>(item)) {
          if (listItem->getValue() == kSectionTabletId ||
              listItem->getValue() == kSectionFileExplorerId) {
            listItem->setVisible(false);
          }
        }
      }
      sectionWindowsSpecificSeparator()->setVisible(false);
      sectionTablet()->setVisible(false);
      sectionFileExplorer()->setVisible(false);
    }
#endif

    // Developer mode
    if (!App::instance()->isDevMode()) {
      sectionListboxDeveloperItem()->setVisible(false);
      sectionDeveloper()->setVisible(false);
    }

    // Reset checkboxes

    // Prevent the user from clicking "Reset" if they don't have anything selected.
    auto validateYesButton = [this] {
      resetSelectedButton()->setEnabled(
        defaultReset()->isSelected() || installedReset()->isSelected() ||
        recentReset()->isSelected() || perfileReset()->isSelected() ||
        windowReset()->isSelected() || toolsReset()->isSelected() || brushesReset()->isSelected() ||
        toolsetResetCheck()->isSelected());

      resetToggle()->setSelected(defaultReset()->isSelected() && installedReset()->isSelected() &&
                                 recentReset()->isSelected() && perfileReset()->isSelected() &&
                                 windowReset()->isSelected() && toolsReset()->isSelected() &&
                                 brushesReset()->isSelected() && toolsetResetCheck()->isSelected());
    };

    defaultReset()->Click.connect(validateYesButton);
    installedReset()->Click.connect(validateYesButton);
    recentReset()->Click.connect(validateYesButton);
    perfileReset()->Click.connect(validateYesButton);
    toolsReset()->Click.connect(validateYesButton);
    windowReset()->Click.connect(validateYesButton);
    brushesReset()->Click.connect(validateYesButton);
    toolsetResetCheck()->Click.connect(validateYesButton);
    resetSelectedButton()->Click.connect([this] { onResetDefault(); });
    resetToggle()->Click.connect([this, validateYesButton] {
      bool toggle = resetToggle()->isSelected();
      defaultReset()->setSelected(toggle);
      installedReset()->setSelected(toggle);
      recentReset()->setSelected(toggle);
      perfileReset()->setSelected(toggle);
      toolsReset()->setSelected(toggle);
      windowReset()->setSelected(toggle);
      brushesReset()->setSelected(toggle);
      toolsetResetCheck()->setSelected(toggle);
      validateYesButton();
    });

    defaultReset()->setSelected(true);

    // Apply button
    buttonApply()->Click.connect([this] { onApply(); });

    // Refill languages combobox when extensions are enabled/disabled
    m_extLanguagesChanges = App::instance()->extensions().LanguagesChange.connect(
      [this] { refillLanguages(); });

    // Reload themes when extensions are enabled/disabled
    m_extThemesChanges = App::instance()->extensions().ThemesChange.connect(
      [this] { reloadThemes(); });

    search()->Change.connect(&OptionsWindow::onSearch, this);

    loadFromPreferences();

    manager()->addMessageFilter(kFocusEnterMessage, this);
  }

  ~OptionsWindow() { manager()->removeMessageFilter(kFocusEnterMessage, this); }

  void loadFromPreferences()
  {
    // Default extension to save files
    fillExtensionsCombobox(defaultExtension(), m_pref.saveFile.defaultExtension());
    fillExtensionsCombobox(exportImageDefaultExtension(),
                           m_pref.exportFile.imageDefaultExtension());
    fillExtensionsCombobox(exportAnimationDefaultExtension(),
                           m_pref.exportFile.animationDefaultExtension());
    fillExtensionsCombobox(exportSpriteSheetDefaultExtension(),
                           m_pref.spriteSheet.defaultExtension());

    // Number of recent items
    recentFiles()->setValue(m_pref.general.recentItems());

    // Color profiles
    updateColorProfileControls(m_pref.color.manage(),
                               m_pref.color.windowProfile(),
                               m_pref.color.windowProfileName(),
                               m_pref.color.workingRgbSpace(),
                               m_pref.color.filesWithProfile(),
                               m_pref.color.missingProfile());

    // Alerts
    openSequence()->setSelectedItemIndex(int(m_pref.openFile.openSequence()));

    // Cursor
    paintingCursorType()->setSelectedItemIndex(int(m_pref.cursor.paintingCursorType()));
    cursorColor()->setColor(m_pref.cursor.cursorColor());

    if (cursorColor()->getColor().getType() == app::Color::MaskType) {
      cursorColorType()->setSelectedItemIndex(0);
      cursorColor()->setVisible(false);
    }
    else {
      cursorColorType()->setSelectedItemIndex(1);
      cursorColor()->setVisible(true);
    }

    // Brush preview
    brushPreview()->setSelectedItemIndex((int)m_pref.cursor.brushPreview());
    tilePreview()->setSelectedItemIndex((int)m_pref.cursor.tilePreview());

    // Guide colors
    layerEdgesColor()->setColor(m_pref.guides.layerEdgesColor());
    autoGuidesColor()->setColor(m_pref.guides.autoGuidesColor());

    // Slices default color
    defaultSliceColor()->setColor(m_pref.slices.defaultColor());

    // Tooltip Delay
    tooltipDelay()->setTextf("%d", m_pref.experimental.tooltipDelay());

    // Timeline
    firstFrame()->setTextf("%d", m_globPref.timeline.firstFrame());

    // Others
    enableDataRecovery()->setSelected(m_pref.general.dataRecovery());

    if (m_pref.general.dataRecovery() && m_pref.general.keepEditedSpriteData())
      keepEditedSpriteData()->setSelected(true);
    else if (!m_pref.general.dataRecovery()) {
      keepEditedSpriteData()->setEnabled(false);
      keepEditedSpriteDataFor()->setEnabled(false);
    }

    keepClosedSpriteOnMemory()->setSelected(m_pref.general.keepClosedSpriteOnMemory());

    dataRecoveryPeriod()->setSelectedItemIndex(dataRecoveryPeriod()->findItemIndexByValue(
      base::convert_to<std::string>(m_pref.general.dataRecoveryPeriod())));

    keepEditedSpriteDataFor()->setSelectedItemIndex(keepEditedSpriteDataFor()->findItemIndexByValue(
      base::convert_to<std::string>(m_pref.general.keepEditedSpriteDataFor())));

    keepClosedSpriteOnMemoryFor()->setSelectedItemIndex(
      keepClosedSpriteOnMemoryFor()->findItemIndexByValue(
        base::convert_to<std::string>(m_pref.general.keepClosedSpriteOnMemoryFor())));

    // If the platform supports native cursors...
    if ((int(m_system->capabilities()) & int(os::Capabilities::CustomMouseCursor)) != 0) {
      nativeCursor()->setSelected(m_pref.cursor.useNativeCursor());

      cursorScale()->setSelectedItemIndex(cursorScale()->findItemIndexByValue(
        base::convert_to<std::string>(m_pref.cursor.cursorScale())));
    }
    else {
      nativeCursor()->setEnabled(false);
    }

    onNativeCursorChange();

    // "Show Aseprite file dialog" option is the inverse of the old
    // experimental "use native file dialog" option
    showAsepriteFileDialog()->setSelected(!m_pref.experimental.useNativeFileDialog());

#if LAF_WINDOWS // Show Tablet section on Windows
    {
      const os::TabletAPI tabletAPI = m_system->tabletOptions().api;
      if (tabletAPI == os::TabletAPI::Wintab)
        tabletApiWintabSystem()->setSelected(true);
      else if (tabletAPI == os::TabletAPI::WintabPackets)
        tabletApiWintabDirect()->setSelected(true);
      else
        tabletApiWindowsPointer()->setSelected(true);

      onTabletAPIChange();
    }
#endif

    nonactiveLayersOpacity()->setValue(m_pref.experimental.nonactiveLayersOpacity());

    m_rgbmapAlgorithmSelector.algorithm(m_pref.quantization.rgbmapAlgorithm());
    m_bestFitCriteriaSelector.criteria(m_pref.quantization.fitCriteria());

    autoScrollSpeed()->setValue(m_pref.editor.autoScrollSpeed());
    autoScrollSpeedPlaceholder()->setVisible(autoScroll()->isSelected());
    autoScroll()->Click.connect([this] {
      autoScrollSpeedPlaceholder()->setVisible(autoScroll()->isSelected());
      layout();
    });

    // Update the one/multiple window buttonset (and keep in on sync
    // with the old/experimental checkbox)
    uiWindows()->setSelectedItem(multipleWindows()->isSelected() ? 1 : 0);

    // Scaling
    selectScalingItems();

    if (App::instance()->isDevMode() &&
        m_system->hasCapability(os::Capabilities::GpuAccelerationSwitch)) {
      gpuAcceleration()->setSelected(m_pref.general.gpu());
    }

    if (m_system->menus())
      showMenuBar()->setSelected(m_pref.general.showMenuBar());

    // Right-click
    rightClickBehavior()->setSelectedItemIndex((int)m_pref.editor.rightClickMode());

    // Undo preferences
    limitUndo()->setSelected(m_pref.undo.sizeLimit() != 0);
    onLimitUndoCheck();

    onChangeBgScope();
    onChangeGridScope();

    // Aseprite format preferences
    celFormat()->setSelectedItemIndex(int(m_pref.asepriteFormat.celFormat()));
    onCelFormatChange();
  }

  bool ok() { return (closer() == buttonOk()); }

  void saveConfig(bool propagate = true)
  {
    // Save preferences in widgets that are bound to options automatically
    if (propagate) {
      Message msg(kSavePreferencesMessage);
      msg.setPropagateToChildren(true);
      sendMessage(&msg);
    }

    // Share crashdb
#if ENABLE_SENTRY
    if (shareCrashdb()->isSelected())
      Sentry::giveConsent();
    else
      Sentry::revokeConsent();
    App::instance()->mainWindow()->updateConsentCheckbox();
#endif

    // Update language
    if (auto item = dynamic_cast<const LangItem*>(language()->getSelectedItem())) {
      Strings::instance()->setCurrentLanguage(item->langId());
    }

    m_globPref.timeline.firstFrame(firstFrame()->textInt());
    m_pref.saveFile.defaultExtension(getExtension(defaultExtension()));
    m_pref.exportFile.imageDefaultExtension(getExtension(exportImageDefaultExtension()));
    m_pref.exportFile.animationDefaultExtension(getExtension(exportAnimationDefaultExtension()));
    m_pref.spriteSheet.defaultExtension(getExtension(exportSpriteSheetDefaultExtension()));
    {
      const int limit = recentFiles()->getValue();
      m_pref.general.recentItems(limit);
      App::instance()->recentFiles()->setLimit(limit);
    }

    const bool expandOnMouseover = expandMenubarOnMouseover()->isSelected();
    ui::MenuBar::setExpandOnMouseover(expandOnMouseover);

    bool timeChanges = false;
    double newPeriod = base::convert_to<double>(dataRecoveryPeriod()->getValue());
    if (enableDataRecovery()->isSelected() != m_pref.general.dataRecovery() ||
        newPeriod != m_pref.general.dataRecoveryPeriod()) {
      m_pref.general.dataRecovery(enableDataRecovery()->isSelected());
      m_pref.general.dataRecoveryPeriod(newPeriod);
      timeChanges = true;
    }

    int newLifespan = base::convert_to<int>(keepEditedSpriteDataFor()->getValue());
    if (keepEditedSpriteData()->isSelected() != m_pref.general.keepEditedSpriteData() ||
        newLifespan != m_pref.general.keepEditedSpriteDataFor()) {
      m_pref.general.keepEditedSpriteData(keepEditedSpriteData()->isSelected());
      m_pref.general.keepEditedSpriteDataFor(newLifespan);
      timeChanges = true;
    }

    double newKeepClosed = base::convert_to<double>(keepClosedSpriteOnMemoryFor()->getValue());
    if (keepClosedSpriteOnMemory()->isSelected() != m_pref.general.keepClosedSpriteOnMemory() ||
        newKeepClosed != m_pref.general.keepClosedSpriteOnMemoryFor()) {
      m_pref.general.keepClosedSpriteOnMemory(keepClosedSpriteOnMemory()->isSelected());
      m_pref.general.keepClosedSpriteOnMemoryFor(newKeepClosed);
      timeChanges = true;
    }

    if (timeChanges) {
#ifdef ENABLE_DATA_RECOVERY
      App::instance()->dataRecovery()->updateConfig();
#endif
      static_cast<UIContext*>(m_context)->closedDocs().updateFromPref(m_pref);
    }

    m_pref.editor.autoScrollSpeed(autoScrollSpeed()->getValue());
    m_pref.editor.rightClickMode(
      static_cast<app::gen::RightClickMode>(rightClickBehavior()->getSelectedItemIndex()));
    if (m_samplingSelector)
      m_samplingSelector->save();
    m_pref.cursor.paintingCursorType(
      static_cast<app::gen::PaintingCursorType>(paintingCursorType()->getSelectedItemIndex()));
    m_pref.cursor.cursorColor(cursorColor()->getColor());
    m_pref.cursor.brushPreview(
      static_cast<app::gen::BrushPreview>(brushPreview()->getSelectedItemIndex()));
    m_pref.cursor.tilePreview(
      static_cast<app::gen::BrushPreview>(tilePreview()->getSelectedItemIndex()));
    m_pref.cursor.useNativeCursor(nativeCursor()->isSelected());
    m_pref.cursor.cursorScale(base::convert_to<int>(cursorScale()->getValue()));
    m_pref.guides.layerEdgesColor(layerEdgesColor()->getColor());
    m_pref.guides.autoGuidesColor(autoGuidesColor()->getColor());
    m_pref.slices.defaultColor(defaultSliceColor()->getColor());

    m_pref.color.workingRgbSpace(
      workingRgbCs()->getItemText(workingRgbCs()->getSelectedItemIndex()));
    m_pref.color.filesWithProfile(filesWithCsMap[filesWithCs()->getSelectedItemIndex()]);
    m_pref.color.missingProfile(missingCsMap[missingCs()->getSelectedItemIndex()]);

    int winCs = windowCs()->getSelectedItemIndex();
    switch (winCs) {
      case 0:  m_pref.color.windowProfile(gen::WindowColorProfile::MONITOR); break;
      case 1:  m_pref.color.windowProfile(gen::WindowColorProfile::SRGB); break;
      default: {
        m_pref.color.windowProfile(gen::WindowColorProfile::SPECIFIC);

        std::string name;
        int j = 2;
        for (auto& cs : m_colorSpaces) {
          // We add ICC profiles only
          auto& gfxCs = cs->gfxColorSpace();
          if (gfxCs->type() != gfx::ColorSpace::ICC)
            continue;

          if (j == winCs) {
            name = gfxCs->name();
            break;
          }
          ++j;
        }

        m_pref.color.windowProfileName(name);
        break;
      }
    }
    update_windows_color_profile_from_preferences();

    m_pref.range.alpha(static_cast<app::gen::AlphaRange>(alpha()->getSelectedItemIndex()));
    m_pref.range.opacity(static_cast<app::gen::AlphaRange>(opacity()->getSelectedItemIndex()));

    // Change sprite grid bounds
    if (m_context && m_context->activeDocument() && m_context->activeDocument()->sprite() &&
        m_context->activeDocument()->sprite()->gridBounds() != gridBounds()) {
      try {
        ContextWriter writer(m_context, 1000);
        Tx tx(writer, Strings::commands_GridSettings(), ModifyDocument);
        tx(new cmd::SetGridBounds(writer.sprite(), gridBounds()));
        tx.commit();
      }
      catch (const std::exception& ex) {
        Console::showException(ex);
      }
    }

    m_curPref->show.grid(gridVisible()->isSelected());
    m_curPref->grid.bounds(gridBounds());
    m_curPref->grid.color(gridColor()->getColor());
    m_curPref->grid.opacity(gridOpacity()->getValue());
    m_curPref->grid.autoOpacity(gridAutoOpacity()->isSelected());

    m_curPref->show.pixelGrid(pixelGridVisible()->isSelected());
    m_curPref->pixelGrid.color(pixelGridColor()->getColor());
    m_curPref->pixelGrid.opacity(pixelGridOpacity()->getValue());
    m_curPref->pixelGrid.autoOpacity(pixelGridAutoOpacity()->isSelected());

    m_curPref->bg.type(app::gen::BgType(checkeredBgSize()->getSelectedItemIndex()));
    if (m_curPref->bg.type() == app::gen::BgType::CHECKERED_CUSTOM) {
      m_curPref->bg.size(
        gfx::Size(checkeredBgCustomW()->textInt(), checkeredBgCustomH()->textInt()));
    }
    m_curPref->bg.zoom(checkeredBgZoom()->isSelected());
    m_curPref->bg.color1(checkeredBgColor1()->getColor());
    m_curPref->bg.color2(checkeredBgColor2()->getColor());

    // Alerts preferences
    m_pref.openFile.openSequence(gen::SequenceDecision(openSequence()->getSelectedItemIndex()));

    int undo_size_limit_value;
    undo_size_limit_value = undoSizeLimit()->textInt();
    undo_size_limit_value = std::clamp(undo_size_limit_value, 0, 999999);

    m_pref.undo.sizeLimit(undo_size_limit_value);

    // Aseprite format preferences
    m_pref.asepriteFormat.celFormat(gen::CelContentFormat(celFormat()->getSelectedItemIndex()));

    // Experimental features
    m_pref.experimental.nonactiveLayersOpacity(nonactiveLayersOpacity()->getValue());
    m_pref.quantization.rgbmapAlgorithm(m_rgbmapAlgorithmSelector.algorithm());
    m_pref.quantization.fitCriteria(m_bestFitCriteriaSelector.criteria());
    m_pref.experimental.tooltipDelay(tooltipDelay()->textInt());

#if LAF_WINDOWS
    // Windows API tablet settings
    {
      os::TabletAPI tabletAPI = os::TabletAPI::Default;
      std::string tabletStr;
      bool wintabState = false;

      if (tabletApiWindowsPointer()->isSelected()) {
        tabletAPI = os::TabletAPI::WindowsPointerInput;
        tabletStr = "pointer";
      }
      else if (tabletApiWintabSystem()->isSelected()) {
        tabletAPI = os::TabletAPI::Wintab;
        tabletStr = "wintab";
        wintabState = true;
      }
      else if (tabletApiWintabDirect()->isSelected()) {
        tabletAPI = os::TabletAPI::WintabPackets;
        tabletStr = "wintab_packets";
        wintabState = true;
      }

      m_pref.tablet.api(tabletStr);
      m_pref.experimental.loadWintabDriver(wintabState);

      manager()->display()->nativeWindow()->setInterpretOneFingerGestureAsMouseMovement(
        oneFingerAsMouseMovement()->isSelected());

      os::TabletOptions options;
      options.api = tabletAPI;
      options.setCursorFix = m_pref.tablet.setCursorFix();
      m_system->setTabletOptions(options);
    }
    // File Explorer Thumbnails
    {
      if (win::set_thumbnail_options("aseprite", windowsFileExplorerThumbnailsOptionsFromUI()))
        m_restartExplorerProc = true;
    }
#endif

    ui::set_use_native_cursors(m_pref.cursor.useNativeCursor());
    ui::set_mouse_cursor_scale(m_pref.cursor.cursorScale());

    // Change theme font
    bool reset_theme = false;
    {
      const FontInfo fontInfo = (customThemeFont()->isSelected() ? themeFont()->info() :
                                                                   FontInfo());
      const FontInfo miniFontInfo = (customMiniFont()->isSelected() ? themeMiniFont()->info() :
                                                                      FontInfo());

      auto fontStr = base::convert_to<std::string>(fontInfo);
      auto miniFontStr = base::convert_to<std::string>(miniFontInfo);

      if (m_pref.theme.font() != fontStr || m_pref.theme.miniFont() != miniFontStr) {
        m_pref.theme.font(fontStr);
        m_pref.theme.miniFont(miniFontStr);

        reset_theme = true;
      }
    }

    bool reset_screen = false;
    const int newScreenScale = base::convert_to<int>(screenScale()->getValue());
    if (newScreenScale != m_pref.general.screenScale()) {
      m_pref.general.screenScale(newScreenScale);
      reset_screen = true;
    }

    const int newUIScale = base::convert_to<int>(uiScale()->getValue());
    if (newUIScale != m_pref.general.uiScale()) {
      m_pref.general.uiScale(newUIScale);
      reset_theme = true;
      reset_screen = true;
    }

    if (reset_theme)
      ui::set_theme(ui::get_theme(), newUIScale);

    if (App::instance()->isDevMode()) {
      const bool newGpu = gpuAcceleration()->isSelected();
      if (newGpu != m_pref.general.gpu()) {
        m_pref.general.gpu(newGpu);
        reset_screen = true;
      }
    }

    if (m_system->menus() && m_pref.general.showMenuBar() != showMenuBar()->isSelected()) {
      m_pref.general.showMenuBar(showMenuBar()->isSelected());
    }

    m_pref.save();

    // Probably it's safe to switch this flag in runtime
    ui::set_multiple_displays(m_pref.experimental.multipleWindows());

    if (reset_screen)
      updateScreenScaling();

    saveToolsetLayout();
  }

  void saveToolsetLayout()
  {
    if (!m_toolsetLayout || !m_toolsetLayout->isDirty())
      return;

    tinyxml2::XMLDocument doc;
    auto* toolsetElem = doc.NewElement("toolset");
    auto* toolsElem = doc.NewElement("tools");
    toolsElem->SetAttribute("id", "_default_");

    for (auto* group = m_toolsetLayout->root()->firstChild(); group; group = group->next()) {
      if (!group->hasChildren())
        continue;

      auto* groupElem = doc.NewElement("group");
      groupElem->SetAttribute("id", group->id().c_str());
      groupElem->SetAttribute("name", group->text().c_str());
      groupElem->SetAttribute("visible", group->isVisible());

      for (auto* tool = group->firstChild(); tool; tool = tool->next()) {
        auto* toolElem = doc.NewElement("tool");
        toolElem->SetAttribute("id", tool->id().c_str());
        toolElem->SetAttribute("visible", tool->isVisible());
        groupElem->InsertEndChild(toolElem);
      }

      toolsElem->InsertEndChild(groupElem);
    }

    toolsetElem->InsertEndChild(toolsElem);
    doc.InsertEndChild(toolsetElem);

    auto& layouts = App::instance()->mainWindow()->layoutSelector()->layouts();
    layouts.setToolsetElement(doc.FirstChildElement("toolset"));
    layouts.saveUserLayouts();

    App::instance()->toolBox()->applyToolsetLayout(doc.FirstChildElement("toolset"));
    ToolBar::instance()->refreshVisibleGroups();
  }

  void restoreTheme()
  {
    if (m_pref.theme.selected() != m_restoreThisTheme) {
      setUITheme(m_restoreThisTheme, false);

      // Restore UI & Screen Scaling
      if (m_restoreUIScaling != m_pref.general.uiScale()) {
        m_pref.general.uiScale(m_restoreUIScaling);
        ui::set_theme(ui::get_theme(), m_restoreUIScaling);
      }

      if (m_restoreScreenScaling != m_pref.general.screenScale()) {
        m_pref.general.screenScale(m_restoreScreenScaling);
        updateScreenScaling();
      }
    }
  }

  void restoreDefaultTheme()
  {
    setUITheme(m_pref.theme.selected.defaultValue(), false);
    const auto& [uiScaling, screenScaling] = SkinTheme::get(this)->preferredScaling();
    m_pref.general.screenScale.setValue(screenScaling);
    m_pref.general.uiScale.setValue(uiScaling);
    updateScreenScaling();
  }

  bool showDialogToInstallExtension(const std::string& filename)
  {
    for (Widget* item : sectionListbox()->children()) {
      if (auto listItem = dynamic_cast<const ListItem*>(item)) {
        if (listItem->getValue() == kSectionExtensionsId) {
          sectionListbox()->selectChild(item);
          break;
        }
      }
    }

    // Get the extension information from the compressed
    // package.json file.
    const ExtensionInfo info = App::instance()->extensions().getCompressedExtensionInfo(filename);
    // Check if the filename corresponds to aseprite-default theme
    if (base::string_to_lower(info.name) == Extension::kAsepriteDefaultThemeExtensionName) {
      ui::Alert::show(Strings::alerts_cannot_install_default_extension());
      return false;
    }

    // Install?
    if (ui::Alert::show(Strings::alerts_install_extension(filename)) != 1)
      return false;

    installExtension(filename);
    return true;
  }

protected:
  void onOpen(Event& evt) override
  {
    sectionListbox()->selectIndex(m_curSection);
    app::gen::Options::onOpen(evt);
  }

private:
  void onInitTheme(InitThemeEvent& ev) override
  {
    app::gen::Options::onInitTheme(ev);

    fontPreview()->setFont(m_font);
    miniFontPreview()->setFont(m_miniFont);
  }

  bool onProcessMessage(Message* msg) override
  {
    switch (msg->type()) {
      case kDropFilesMessage: {
        base::paths files = static_cast<DropFilesMessage*>(msg)->files();
        for (const auto& fn : files) {
          const auto& extension = base::string_to_lower(base::get_file_extension(fn));
          if (extension == "aseprite-extension" || extension == "zip")
            showDialogToInstallExtension(fn);
        }
        return true;
      }

      case kFocusEnterMessage:
        // Resets the search when we focus any widget that has mouse interaction, unless it's in the
        // section list
        if (!search()->text().empty()) {
          if (auto* recipient = msg->recipient();
              recipient &&
              (recipient == sectionListbox() ||
               (recipient->type() == kListItemWidget && recipient->parent() == sectionListbox()) ||
               recipient == search() || recipient->hasFlags(IGNORE_MOUSE)))
            return false;

          search()->clear();
          onSearch();
        }
        break;
    }
    return Window::onProcessMessage(msg);
  }

  void fillThemeVariants()
  {
    if (themeVariants()->children().size() > 1) {
      auto* prev = themeVariants()->lastChild();
      themeVariants()->removeChild(prev);
      prev->deferDelete();
    }

    size_t count = 0;
    for (const auto* ext : App::instance()->extensions()) {
      if (ext->isCurrentTheme()) {
        count = ext->themes().size();
        if (count < 2)
          break; // No variants

        if (count > 3) {
          auto* dropdown = new ComboBox();
          for (const auto& [id, info] : ext->themes()) {
            const auto index = dropdown->addItem(new ThemeVariantComboItem(id, info.variant));
            if (id == Preferences::instance().theme.selected())
              dropdown->setSelectedItemIndex(index);
          }
          dropdown->Change.connect([this, dropdown] {
            auto* item = static_cast<ThemeVariantComboItem*>(dropdown->getSelectedItem());
            setUITheme(item->themeId(), false, false);
          });
          themeVariants()->addChild(dropdown);
        }
        else {
          auto* switcher = new ButtonSet(count);
          for (const auto& [id, info] : ext->themes()) {
            auto* item = switcher->addItem(new ThemeVariantItem(this, id, info.variant));
            if (id == Preferences::instance().theme.selected())
              switcher->setSelectedItem(item, false);
          }
          themeVariants()->addChild(switcher);
        }
        break;
      }
    }
    themeModeLabel()->setBuddy(themeVariants()->lastChild());
    themeVariants()->setVisible(count >= 2);
    themeVariants()->initTheme();
  }

  void fillThemeFonts()
  {
    auto& pref = Preferences::instance();
    const FontInfo fontInfo = base::convert_to<FontInfo>(pref.theme.font());
    const FontInfo miniInfo = base::convert_to<FontInfo>(pref.theme.miniFont());

    customThemeFont()->setSelected(fontInfo.isValid());
    customMiniFont()->setSelected(miniInfo.isValid());

    themeFont()->setEnabled(fontInfo.isValid());
    themeMiniFont()->setEnabled(miniInfo.isValid());

    themeFont()->setInfo(fontInfo, FontEntry::From::Init);
    themeMiniFont()->setInfo(miniInfo, FontEntry::From::Init);
  }

  void onSwitchCustomFontCheckBox(CheckBox* fontCheckBox, FontEntry* fontEntry, const FontInfo& fi)
  {
    const bool state = fontCheckBox->isSelected();
    fontEntry->setEnabled(state);
    fontEntry->setInfo(fi, FontEntry::From::Init);
  }

  void updateFontPreviews()
  {
    m_font = Fonts::instance()->fontFromInfo(themeFont()->info());
    m_miniFont = Fonts::instance()->fontFromInfo(themeMiniFont()->info());
    if (!m_miniFont)
      m_miniFont = skin::SkinTheme::get(this)->getMiniFont();

    fontPreview()->setFont(m_font);
    miniFontPreview()->setFont(m_miniFont);
    layout();
  }

  void fillExtensionsCombobox(ui::ComboBox* combobox, const std::string& defExt)
  {
    base::paths exts = get_writable_extensions();
    for (const auto& e : exts) {
      int index = combobox->addItem(e);
      if (base::utf8_icmp(e, defExt) == 0)
        combobox->setSelectedItemIndex(index);
    }
  }

  std::string getExtension(ui::ComboBox* combobox)
  {
    Widget* defExt = combobox->getSelectedItem();
    ASSERT(defExt);
    return (defExt ? defExt->text() : std::string());
  }

  void selectScalingItems()
  {
    // Screen/UI Scale
    screenScale()->setSelectedItemIndex(screenScale()->findItemIndexByValue(
      base::convert_to<std::string>(m_pref.general.screenScale())));

    uiScale()->setSelectedItemIndex(
      uiScale()->findItemIndexByValue(base::convert_to<std::string>(m_pref.general.uiScale())));
  }

  void updateScreenScaling()
  {
    ui::Manager* manager = ui::Manager::getDefault();
    manager->updateAllDisplays(m_pref.general.screenScale(), m_pref.general.gpu());
  }

  void onApply()
  {
    saveConfig();
    m_restoreThisTheme = m_pref.theme.selected();
    m_restoreScreenScaling = m_pref.general.screenScale();
    m_restoreUIScaling = m_pref.general.uiScale();
  }

  void onResetDefault()
  {
    if (ui::Alert::show(Strings::alerts_reset_default_confirm()) != 1)
      return;

    if (recentReset()->isSelected()) {
      auto prevLimit = m_pref.general.recentItems();
      App::instance()->recentFiles()->setLimit(0);
      App::instance()->recentFiles()->setLimit(prevLimit);
    }

    if (installedReset()->isSelected()) {
      // If we're not on the default theme, restore it, since we're gonna be deleting it.
      restoreDefaultTheme();

      // Load a list with the extensions we can uninstall first, to avoid iterator issues when
      // deleting in-loop.
      Extensions::List uninstall;
      for (auto* e : App::instance()->extensions()) {
        if (!e->canBeUninstalled())
          continue;

        uninstall.push_back(e);
      }

      for (auto* e : uninstall) {
        try {
          App::instance()->extensions().uninstallExtension(e, DeletePluginPref::Yes);
        }
        catch (const std::exception& ex) {
          LOG(ERROR,
              "Uninstalling extension '%s' failed with error '%s'\n",
              e->displayName().c_str(),
              ex.what());
          Console::showException(ex);
        }
      }

      ResourceFinder rf;
      rf.includeUserDir("palettes");
      const auto& paletteDir = rf.defaultFilename();
      for (const auto& item : base::list_files(paletteDir)) {
        const auto path = base::join_path(paletteDir, item);
        if (base::is_file(path) && item != "default.ase" &&
            base::string_to_lower(base::get_file_extension(path)) == "ase") {
          try {
            base::delete_file(path);
            LOG(VERBOSE, "Deleted palette: '%s'\n", item.c_str());
          }
          catch (const std::exception& ex) {
            LOG(ERROR, "Error deleting palette file: %s - %s", path.c_str(), ex.what());
          }
        }
      }
    }

    if (perfileReset()->isSelected()) {
      ResourceFinder rf;
      rf.includeUserDir("files");
      const auto& filesDirectory = rf.defaultFilename();

      for (const auto& item : base::list_files(filesDirectory)) {
        const auto path = base::join_path(filesDirectory, item);
        if (base::is_file(path) && base::string_to_lower(base::get_file_extension(path)) == "ini") {
          try {
            base::delete_file(path);
            LOG(VERBOSE, "Deleted per-file setting '%s'\n", item.c_str());
          }
          catch (const std::exception& ex) {
            LOG(ERROR, "Error deleting ini file: %s - %s", path.c_str(), ex.what());
          }
        }
      }
    }

    if (toolsReset()->isSelected()) {
      auto* toolBox = App::instance()->toolBox();
      for (tools::ToolIterator it = toolBox->begin(); it != toolBox->end(); ++it) {
        tools::Tool* tool = *it;
        m_pref.resetToolPreferences(tool);
        LOG(VERBOSE, "Reset tool preferences for tool '%s'\n", tool->getId().c_str());
      }
    }

    if (windowReset()->isSelected()) {
      // TODO avoid enumerating all config sections here
      static constexpr auto windowSections = {
        "GfxMode",           "CanvasSize",        "CelProperties",     "ChangePixelFormat",
        "ExportSpriteSheet", "ImportSpriteSheet", "KeyboardShortcuts", "LayerProperties",
        "MaskColor",         "ExportFile",        "SpriteProperties",  "SpriteSize",
        "UndoHistory",       "FileSelector",      "MiniEditor",        "BrightnessContrast",
        "ConvolutionMatrix", "Despeckle",         "HueSaturation",     "InvertColor",
        "Outline",           "Replace Color"
      };
      for (const auto* windowSection : windowSections)
        del_window_pos(windowSection);
    }

    if (brushesReset()->isSelected()) {
      const auto userBrushPath = AppBrushes::userBrushesFilename();
      if (base::is_file(userBrushPath)) {
        try {
          base::delete_file(userBrushPath);
          LOG(VERBOSE, "Deleted user brushes file");

          App::instance()->brushes().reset();
        }
        catch (const std::exception& ex) {
          LOG(ERROR, "Error resetting user brushes: %s - %s", userBrushPath.c_str(), ex.what());
        }
      }
    }

    if (toolsetResetCheck()->isSelected())
      onResetToolset();

    if (defaultReset()->isSelected()) {
      onResetAlerts();
      onResetBg();
      onResetColorManagement();
      onResetGrid();
      onResetTimelineSel();
#ifdef ENABLE_SCRIPTING
      onRevokeAllPermissions(false);
#endif

      // If we're not on the default theme, restore it.
      m_restoreThisTheme = m_pref.theme.selected.defaultValue();
      restoreTheme();

      // Resetting all things.
      for (Section* section : m_pref.sectionList()) {
        if (strcmp(section->name(), "updater") == 0)
          continue; // Ignore updater to preserve the UUID and other data.
        for (OptionBase* option : section->optionList()) {
          option->resetToDefault();
        }
        section->save();
      }

      restoreDefaultTheme();

      m_pref.save();
      loadFromPreferences();

      // Temporarily set the language preference to an empty string
      // to avoid setCurrentLanguage ignoring the change.
      m_pref.general.language("");
      Strings::instance()->setCurrentLanguage(Strings::kDefLanguage);

      // Language reset
      refillLanguages();
    }

    saveConfig(false);
    closeWindow(nullptr);
  }

  void onNativeCursorChange()
  {
    bool state =
      // If the platform supports custom cursors...
      ((m_system->hasCapability(os::Capabilities::CustomMouseCursor)) &&
       // If the native cursor option is not selec
       !nativeCursor()->isSelected());

    cursorScaleLabel()->setEnabled(state);
    cursorScale()->setEnabled(state);
  }

  void onChangeSection()
  {
    ListItem* item = static_cast<ListItem*>(sectionListbox()->getSelectedChild());
    if (!item)
      return;

    m_curSection = sectionListbox()->getSelectedIndex();

    // General section
    if (item->getValue() == kSectionGeneralId)
      loadLanguages();
    // Load toolset tree
    else if (item->getValue() == kSectionToolsetId)
      loadToolsetLayout();
    // Background section
    else if (item->getValue() == kSectionBgId)
      onChangeBgScope();
    // Grid section
    else if (item->getValue() == kSectionGridId)
      onChangeGridScope();
    // Load themes
    else if (item->getValue() == kSectionThemeId)
      loadThemes();
    // Load extension
    else if (item->getValue() == kSectionExtensionsId)
      loadExtensions();
    // Load permissions
    else if (item->getValue() == kSectionSecurityId)
      loadPermissions();

    panel()->showChild(findChild(item->getValue().c_str()));
  }

  void onLanguageChange()
  {
    auto* item = dynamic_cast<const LangItem*>(language()->getSelectedItem());
    if (!item)
      return;

    const std::string lang = item->langId();
    const bool state = (lang == "ar" || lang == "ja" || lang == "ko" || lang == "th" ||
                        lang == "yue_Hant" || lang == "zh_Hans" || lang == "zh_Hant");
    fontWarningFiller()->setVisible(state);
    fontWarning()->setVisible(state);
    layout();

    // Clear search text cache inside widgets
    WidgetsList allWidgets;
    allWidgetsIn(this, allWidgets);
    for (auto* widget : allWidgets)
      widget->removeProperty(SearchTextProperty::Name);
  }

  void onClearRecentFiles() { App::instance()->recentFiles()->clear(); }

  void onColorManagement()
  {
    const bool state = colorManagement()->isSelected();
    windowCsLabel()->setEnabled(state);
    windowCs()->setEnabled(state);
    workingRgbCsLabel()->setEnabled(state);
    workingRgbCs()->setEnabled(state);
    filesWithCsLabel()->setEnabled(state);
    filesWithCs()->setEnabled(state);
    missingCsLabel()->setEnabled(state);
    missingCs()->setEnabled(state);

    alpha()->setSelectedItemIndex(static_cast<int>(m_pref.range.alpha()));
    opacity()->setSelectedItemIndex(static_cast<int>(m_pref.range.opacity()));
  }

  void onResetColorManagement()
  {
    updateColorProfileControls(m_pref.color.manage.defaultValue(),
                               m_pref.color.windowProfile.defaultValue(),
                               m_pref.color.windowProfileName.defaultValue(),
                               m_pref.color.workingRgbSpace.defaultValue(),
                               m_pref.color.filesWithProfile.defaultValue(),
                               m_pref.color.missingProfile.defaultValue());
  }

  void updateColorProfileControls(const bool manage,
                                  const app::gen::WindowColorProfile windowProfile,
                                  const std::string& windowProfileName,
                                  const std::string& workingRgbSpace,
                                  const app::gen::ColorProfileBehavior filesWithProfile,
                                  const app::gen::ColorProfileBehavior missingProfile)
  {
    colorManagement()->setSelected(manage);

    // Window color profile
    {
      int i = 0;
      if (windowProfile == gen::WindowColorProfile::MONITOR)
        i = 0;
      else if (windowProfile == gen::WindowColorProfile::SRGB)
        i = 1;

      // Delete previous added items in the combobox for each display
      // (we'll re-add them below).
      while (windowCs()->getItem(2))
        windowCs()->deleteItem(2);

      int j = 2;
      for (auto& cs : m_colorSpaces) {
        // We add ICC profiles only
        auto& gfxCs = cs->gfxColorSpace();
        if (gfxCs->type() != gfx::ColorSpace::ICC)
          continue;

        auto& name = gfxCs->name();
        windowCs()->addItem(fmt::format(m_templateTextForDisplayCS, name));
        if (windowProfile == gen::WindowColorProfile::SPECIFIC && windowProfileName == name) {
          i = j;
        }
        ++j;
      }
      windowCs()->setSelectedItemIndex(i);
    }

    // Working color profile
    for (auto child : *workingRgbCs()) {
      if (child->text() == workingRgbSpace) {
        workingRgbCs()->setSelectedItem(child);
        break;
      }
    }

    for (int i = 0; i < sizeof(filesWithCsMap) / sizeof(filesWithCsMap[0]); ++i) {
      if (filesWithCsMap[i] == filesWithProfile) {
        filesWithCs()->setSelectedItemIndex(i);
        break;
      }
    }

    for (int i = 0; i < sizeof(missingCsMap) / sizeof(missingCsMap[0]); ++i) {
      if (missingCsMap[i] == missingProfile) {
        missingCs()->setSelectedItemIndex(i);
        break;
      }
    }

    onColorManagement();
  }

  void onResetAlerts()
  {
    fileFormatDoesntSupportAlert()->resetWithDefaultValue();
    exportAnimationInSequenceAlert()->resetWithDefaultValue();
    overwriteFilesOnExportAlert()->resetWithDefaultValue();
    overwriteFilesOnExportSpriteSheetAlert()->resetWithDefaultValue();
    deleteTilemapDeleteUnusedTilesetAlert()->resetWithDefaultValue();
    advancedModeAlert()->resetWithDefaultValue();
    invalidFgBgColorAlert()->resetWithDefaultValue();
    runScriptAlert()->resetWithDefaultValue();
    cssOptionsAlert()->resetWithDefaultValue();
    gifOptionsAlert()->resetWithDefaultValue();
    jpegOptionsAlert()->resetWithDefaultValue();
    svgOptionsAlert()->resetWithDefaultValue();
    tgaOptionsAlert()->resetWithDefaultValue();
    webpOptionsAlert()->resetWithDefaultValue();
  }

  void onChangeBgScope()
  {
    const int item = bgScope()->getSelectedItemIndex();
    switch (item) {
      case 0: m_curPref = &m_globPref; break;
      case 1: m_curPref = &m_docPref; break;
    }

    checkeredBgSize()->setSelectedItemIndex(int(m_curPref->bg.type()));
    checkeredBgZoom()->setSelected(m_curPref->bg.zoom());
    checkeredBgColor1()->setColor(m_curPref->bg.color1());
    checkeredBgColor2()->setColor(m_curPref->bg.color2());

    onCheckeredBgSizeChange();
  }

  void onCheckeredBgSizeChange()
  {
    if (checkeredBgSize()->getSelectedItemIndex() == int(app::gen::BgType::CHECKERED_CUSTOM)) {
      checkeredBgCustomW()->setTextf("%d", m_curPref->bg.size().w);
      checkeredBgCustomH()->setTextf("%d", m_curPref->bg.size().h);
      checkeredBgCustomW()->setVisible(true);
      checkeredBgCustomH()->setVisible(true);
    }
    else {
      checkeredBgCustomW()->setVisible(false);
      checkeredBgCustomH()->setVisible(false);
    }
    sectionBg()->layout();
  }

  void onChangeGridScope()
  {
    int item = gridScope()->getSelectedItemIndex();

    switch (item) {
      case 0: m_curPref = &m_globPref; break;
      case 1: m_curPref = &m_docPref; break;
    }

    gridVisible()->setSelected(m_curPref->show.grid());
    const auto& gridBounds = m_curPref->grid.bounds();
    gridX()->setTextf("%d", gridBounds.x);
    gridY()->setTextf("%d", gridBounds.y);
    gridW()->setTextf("%d", gridBounds.w);
    gridH()->setTextf("%d", gridBounds.h);

    gridColor()->setColor(m_curPref->grid.color());
    gridOpacity()->setValue(m_curPref->grid.opacity());
    gridAutoOpacity()->setSelected(m_curPref->grid.autoOpacity());

    pixelGridVisible()->setSelected(m_curPref->show.pixelGrid());
    pixelGridColor()->setColor(m_curPref->pixelGrid.color());
    pixelGridOpacity()->setValue(m_curPref->pixelGrid.opacity());
    pixelGridAutoOpacity()->setSelected(m_curPref->pixelGrid.autoOpacity());
  }

  void onResetBg()
  {
    DocumentPreferences& pref = m_globPref;

    // Reset global preferences (use default values specified in pref.xml)
    if (m_curPref == &m_globPref) {
      checkeredBgSize()->setSelectedItemIndex(int(pref.bg.type.defaultValue()));
      checkeredBgCustomW()->setVisible(false);
      checkeredBgCustomH()->setVisible(false);
      checkeredBgZoom()->setSelected(pref.bg.zoom.defaultValue());
      checkeredBgColor1()->setColor(pref.bg.color1.defaultValue());
      checkeredBgColor2()->setColor(pref.bg.color2.defaultValue());
    }
    // Reset document preferences with global settings
    else {
      checkeredBgSize()->setSelectedItemIndex(int(pref.bg.type()));
      checkeredBgZoom()->setSelected(pref.bg.zoom());
      checkeredBgColor1()->setColor(pref.bg.color1());
      checkeredBgColor2()->setColor(pref.bg.color2());
    }
  }

  void onResetGrid()
  {
    DocumentPreferences& pref = m_globPref;

    // Reset global preferences (use default values specified in pref.xml)
    if (m_curPref == &m_globPref) {
      gridVisible()->setSelected(pref.show.grid.defaultValue());
      const auto& defaultBounds = pref.grid.bounds.defaultValue();
      gridX()->setTextf("%d", defaultBounds.x);
      gridY()->setTextf("%d", defaultBounds.y);
      gridW()->setTextf("%d", defaultBounds.w);
      gridH()->setTextf("%d", defaultBounds.h);

      gridColor()->setColor(pref.grid.color.defaultValue());
      gridOpacity()->setValue(pref.grid.opacity.defaultValue());
      gridAutoOpacity()->setSelected(pref.grid.autoOpacity.defaultValue());

      pixelGridVisible()->setSelected(pref.show.pixelGrid.defaultValue());
      pixelGridColor()->setColor(pref.pixelGrid.color.defaultValue());
      pixelGridOpacity()->setValue(pref.pixelGrid.opacity.defaultValue());
      pixelGridAutoOpacity()->setSelected(pref.pixelGrid.autoOpacity.defaultValue());
    }
    // Reset document preferences with global settings
    else {
      gridVisible()->setSelected(pref.show.grid());
      const auto& prefBounds = pref.grid.bounds();
      gridX()->setTextf("%d", prefBounds.x);
      gridY()->setTextf("%d", prefBounds.y);
      gridW()->setTextf("%d", prefBounds.w);
      gridH()->setTextf("%d", prefBounds.h);

      gridColor()->setColor(pref.grid.color());
      gridOpacity()->setValue(pref.grid.opacity());
      gridAutoOpacity()->setSelected(pref.grid.autoOpacity());

      pixelGridVisible()->setSelected(pref.show.pixelGrid());
      pixelGridColor()->setColor(pref.pixelGrid.color());
      pixelGridOpacity()->setValue(pref.pixelGrid.opacity());
      pixelGridAutoOpacity()->setSelected(pref.pixelGrid.autoOpacity());
    }
  }

  void onLocateCrashFolder()
  {
    app::launcher::open_folder(base::get_file_path(App::instance()->memoryDumpFilename()));
  }

  void onLocateConfigFile() { app::launcher::open_folder(app::main_config_filename()); }

  void onLimitUndoCheck()
  {
    if (limitUndo()->isSelected()) {
      undoSizeLimit()->setEnabled(true);
      undoSizeLimit()->setTextf("%d", m_pref.undo.sizeLimit());
    }
    else {
      undoSizeLimit()->setEnabled(false);
      undoSizeLimit()->setText(kInfiniteSymbol);
    }
  }

  void refillLanguages()
  {
    language()->deleteAllItems();
    loadLanguages();
  }

  static TreeNode* makeToolNode(tools::Tool* tool, skin::SkinTheme* theme)
  {
    const skin::SkinPartPtr icon = theme->getToolPart(tool->getId().c_str());
    auto* node = new TreeNode(tool->getText(), icon);
    node->setId(tool->getId());
    return node;
  }

  static std::string groupNameFormatting(const std::string& id)
  {
    std::string name = id;
    for (auto& c : name) {
      if (c == '_')
        c = ' ';
      else
        c = std::toupper(c);
    }
    return name;
  }

  void onResetToolset()
  {
    auto& layouts = App::instance()->mainWindow()->layoutSelector()->layouts();
    layouts.setToolsetElement(nullptr);
    layouts.saveUserLayouts();

    App::instance()->toolBox()->applyToolsetLayout(nullptr);
    ToolBar::instance()->refreshVisibleGroups();

    if (m_toolsetLayout) {
      m_toolsetLayout->parent()->removeChild(m_toolsetLayout);
      delete m_toolsetLayout;
      m_toolsetLayout = nullptr;
    }
    loadToolsetLayout();
    toolsetView()->layout();
  }

  void loadToolsetLayout()
  {
    if (m_toolsetLayout)
      return;

    auto* toolbox = App::instance()->toolBox();
    auto* theme = static_cast<skin::SkinTheme*>(this->theme());
    auto* toolsetRoot = new TreeNode("");

    auto& layouts = App::instance()->mainWindow()->layoutSelector()->layouts();
    auto* toolsetElem = layouts.toolsetElement();
    auto* toolsElem = toolsetElem ? toolsetElem->FirstChildElement("tools") : nullptr;

    if (toolsElem) {
      for (auto* groupElem = toolsElem->FirstChildElement("group"); groupElem;
           groupElem = groupElem->NextSiblingElement("group")) {
        const char* groupId = groupElem->Attribute("id");
        if (!groupId)
          continue;

        const char* groupName = groupElem->Attribute("name");
        auto* toolGroup = new TreeNode(groupName ? groupName : groupNameFormatting(groupId));
        toolGroup->setId(groupId);
        toolGroup->setVisible(groupElem->BoolAttribute("visible", true));
        toolsetRoot->addChild(toolGroup);

        for (auto* toolElem = groupElem->FirstChildElement("tool"); toolElem;
             toolElem = toolElem->NextSiblingElement("tool")) {
          const char* toolId = toolElem->Attribute("id");
          if (!toolId)
            continue;

          auto* tool = toolbox->getToolById(std::string(toolId));
          if (!tool)
            continue;

          auto* toolNode = makeToolNode(tool, theme);
          toolNode->setVisible(toolElem->BoolAttribute("visible", true));
          if (!toolGroup->icon())
            toolGroup->setIcon(toolNode->icon());
          toolGroup->addChild(toolNode);
        }
      }
    }
    else {
      for (auto it = toolbox->begin_group(); it != toolbox->end_group(); ++it) {
        auto* groupIt = *it;
        auto* toolGroup = new TreeNode(groupNameFormatting(groupIt->id()));
        toolGroup->setId(groupIt->id());
        toolsetRoot->addChild(toolGroup);

        for (auto* tool : *toolbox) {
          if (tool->getGroup() == groupIt) {
            auto* toolNode = makeToolNode(tool, theme);
            if (!toolGroup->icon())
              toolGroup->setIcon(toolNode->icon());
            toolGroup->addChild(toolNode);
          }
        }
      }
    }

    m_toolsetLayout = new ToolsetTree();
    m_toolsetLayout->setColoredIcons(true);
    m_toolsetLayout->setRoot(toolsetRoot);
    for (auto* group = toolsetRoot->firstChild(); group; group = group->next())
      m_toolsetLayout->updateGroupName(group);
    toolsetView()->attachToView(m_toolsetLayout);
  }

  void loadLanguages()
  {
    // Languages already loaded
    if (language()->getItemCount() > 0)
      return;

    // Check if the current language exists, in other case select English.
    Strings* strings = Strings::instance();
    std::string curLang = strings->currentLanguage();
    bool found = false;
    for (const LangInfo& lang : strings->availableLanguages()) {
      if (lang.id == curLang) {
        found = true;
        break;
      }
    }
    if (!found)
      curLang = Strings::kDefLanguage;

    // Select current language by lang ID
    for (const LangInfo& lang : strings->availableLanguages()) {
      int i = language()->addItem(new LangItem(lang));
      if (lang.id == curLang)
        language()->setSelectedItemIndex(i);
    }
  }

  void reloadThemes()
  {
    while (auto child = themeList()->lastChild())
      delete child;

    loadThemes();
  }

  void loadThemes()
  {
    // Themes already loaded
    if (themeList()->getItemsCount() > 0)
      return;

    auto theme = skin::SkinTheme::get(this);
    auto userFolder = userThemeFolder();
    auto folders = themeFolders();
    std::sort(folders.begin(), folders.end());
    const auto& selectedPath = theme->path();

    bool first = true;
    for (const auto& path : folders) {
      auto files = base::list_files(path);

      // Only one empty theme folder: the user folder
      if (files.empty() && path != userFolder)
        continue;

      std::sort(files.begin(), files.end());
      for (auto& fn : files) {
        std::string fullPath = base::normalize_path(base::join_path(path, fn));
        if (!base::is_directory(fullPath))
          continue;

        if (first) {
          first = false;
          themeList()->addChild(new SeparatorInView(base::normalize_path(path), HORIZONTAL));
        }

        ThemeItem* item = new ThemeItem(fn, fullPath);
        themeList()->addChild(item);

        // Selected theme
        if (fullPath == selectedPath)
          themeList()->selectChild(item);
      }
    }

    // Themes from extensions
    first = true;
    for (auto ext : App::instance()->extensions()) {
      if (!ext->isEnabled())
        continue;

      if (ext->themes().empty() || isExtensionADuplicatedDefaultTheme(ext))
        continue;

      if (first) {
        first = false;
        themeList()->addChild(new SeparatorInView(Strings::options_extension_themes(), HORIZONTAL));
      }

      for (auto it : ext->themes()) {
        ThemeItem* item =
          new ThemeItem(it.first, it.second.path, ext->displayName(), it.second.variant);
        themeList()->addChild(item);

        // Selected theme
        if (it.second.path == selectedPath)
          themeList()->selectChild(item);
      }
    }

    themeList()->layout();
  }

  void loadExtensionsByCategory(const Extension::Category category, const std::string& label)
  {
    bool hasItems = false;
    auto sep = new ExtensionCategorySeparator(category, label);
    extensionsList()->addChild(sep);
    for (auto e : App::instance()->extensions()) {
      if (e->category() == category) {
        if (category == Extension::Category::Themes && isExtensionADuplicatedDefaultTheme(e))
          continue;
        ExtensionItem* item = new ExtensionItem(e);
        extensionsList()->addChild(item);
        hasItems = true;
      }
    }
    sep->setVisible(hasItems);
  }

  void loadExtensions()
  {
    // Extensions already loaded
    if (extensionsList()->getItemsCount() > 0)
      return;

    loadExtensionsByCategory(Extension::Category::Keys, Strings::options_keys_extensions());

    loadExtensionsByCategory(Extension::Category::Languages,
                             Strings::options_language_extensions());

    loadExtensionsByCategory(Extension::Category::Themes, Strings::options_theme_extensions());

#ifdef ENABLE_SCRIPTING
    loadExtensionsByCategory(Extension::Category::Scripts, Strings::options_script_extensions());
#endif

    loadExtensionsByCategory(Extension::Category::Palettes, Strings::options_palette_extensions());

    loadExtensionsByCategory(Extension::Category::DitheringMatrices,
                             Strings::options_dithering_matrix_extensions());

    loadExtensionsByCategory(Extension::Category::Multiple, Strings::options_multiple_extensions());

    onExtensionChange();
    extensionsList()->layout();
  }

#ifdef ENABLE_SCRIPTING
  class PermTreeNode : public TreeNode {
  public:
    enum class Type : uint8_t {
      // permission, allowed
      Permission,
      // permission, match, allowed
      Match,
      FullAccess,
      // script, isExtension
      Script
    };

    explicit PermTreeNode(const Type type,
                          const std::string& text,
                          const SkinPartPtr& icon = nullptr)
      : TreeNode(text, icon)
      , m_type(type)
      , m_allowed(false)
      , m_isExtension(false) {};

    Type type() const { return m_type; }

    script::Permission permission() const
    {
      ASSERT(m_type == Type::Permission || m_type == Type::Match);
      return m_permission;
    }

    void setPermission(const script::Permission permission)
    {
      ASSERT(m_type == Type::Permission || m_type == Type::Match);
      m_permission = permission;
    }

    bool isAllowed() const
    {
      ASSERT(m_type == Type::Permission || m_type == Type::Match);
      return m_allowed;
    }

    void setIsAllowed(const bool allowed)
    {
      ASSERT(m_type == Type::Permission || m_type == Type::Match);
      m_allowed = allowed;
    }

    const std::string& match() const
    {
      ASSERT(m_type == Type::Match);
      return m_match;
    }

    void setMatch(const std::string& match)
    {
      ASSERT(m_type == Type::Match);
      m_match = match;
    }

    bool isExtension() const
    {
      ASSERT(m_type == Type::Script);
      return m_isExtension;
    }

    void setIsExtension(const bool isExtension)
    {
      ASSERT(m_type == Type::Script);
      m_isExtension = isExtension;
    }

    const std::string& script() const
    {
      ASSERT(m_type == Type::Script);
      return m_script;
    }

    void setScript(const std::string& script)
    {
      ASSERT(m_type == Type::Script);
      m_script = script;
    }

  private:
    Type m_type;
    script::Permission m_permission = script::Permission::Unknown;
    bool m_allowed;
    std::string m_match;
    bool m_isExtension;
    std::string m_script;
  };

#endif

  void loadPermissions()
  {
#ifdef ENABLE_SCRIPTING
    if (permissionsTree()->root())
      return;

    ResourceFinder rf;
    rf.includeUserDir("scripts");
    const std::string& scriptsDir = rf.getFirstOrCreateDefault();

    const auto* theme = SkinTheme::get(this);
    const auto fileIcon = theme->parts.iconTreeFile();
    const auto extIcon = theme->parts.iconTreeExtension();
    const auto allowIcon = theme->parts.iconTreeCheck();
    const auto denyIcon = theme->parts.iconTreeStop();
    const auto urldIcon = theme->parts.palOptions();

    try {
      auto root = std::make_unique<TreeNode>(Strings::options_section_security_permissions());
      const auto* storage = script::PermissionStorage::instance();
      for (const auto& script : storage->scripts()) {
        auto name = script;
        auto icon = fileIcon;
        bool isExtension = false;
        if (script.rfind(scriptsDir, 0) == 0) {
          name = script.substr(scriptsDir.size() + 1);
        }
        else if (script.rfind(script::Engine::kExtensionPrefix, 0) == 0) {
          name = script.substr(std::strlen(script::Engine::kExtensionPrefix));
          icon = extIcon;
          isExtension = true;
        }

        auto scriptNode = std::make_unique<PermTreeNode>(PermTreeNode::Type::Script, name, icon);
        scriptNode->setIsExtension(isExtension);
        scriptNode->setScript(script);

        if (storage->getFullAccess(script)) {
          auto fullAccess = std::make_unique<PermTreeNode>(PermTreeNode::Type::FullAccess,
                                                           Strings::options_full_access(),
                                                           theme->parts.iconTreeAlert());
          fullAccess->setTooltip(Strings::options_full_access_tooltip(
            isExtension ? Strings::script_access_extension() : Strings::script_access_script()));
          scriptNode->addChild(fullAccess.release());
          root->addChild(scriptNode.release());
          continue;
        }

        for (const auto& permission : storage->stored(script)) {
          const std::string permissionString(script::permission_to_string(permission));
          const std::string& permName = Strings::instance()->translate(
            fmt::format("script_access.permission_{}", permissionString).c_str());
          std::unique_ptr<PermTreeNode> permNode;

          if (script::permission_supports_matching(permission)) {
            permNode = std::make_unique<PermTreeNode>(PermTreeNode::Type::Permission,
                                                      permName + ":",
                                                      urldIcon);
            for (const auto& [match, allowed] : storage->matches(script, permission)) {
              auto* matchNode =
                new PermTreeNode(PermTreeNode::Type::Match, match, allowed ? allowIcon : denyIcon);
              matchNode->setMatch(match);
              matchNode->setIsAllowed(allowed);
              permNode->addChild(matchNode);
            }

            if (!permNode->hasChildren())
              continue; // No URLs in this one, no need to add it.
          }
          else {
            const bool allowed = storage->get(script, permission).value_or(false);
            permNode = std::make_unique<PermTreeNode>(PermTreeNode::Type::Permission,
                                                      permName,
                                                      (allowed ? allowIcon : denyIcon));
            permNode->setIsAllowed(allowed);
          }

          permNode->setPermission(permission);
          scriptNode->addChild(permNode.release());
        }

        if (scriptNode->hasChildren())
          root->addChild(scriptNode.release());
      }

      revokeAllPermissions()->setEnabled(root->hasChildren());

      if (!root->hasChildren()) {
        auto* noPermissionsNode = new TreeNode(Strings::options_no_permissions(), denyIcon);
        noPermissionsNode->setTooltip(Strings::options_no_permissions_tooltip());
        root->addChild(noPermissionsNode);
      }

      permissionsTree()->setRoot(root.release());
    }
    catch (const std::exception& e) {
      auto* errorNode = new TreeNode(Strings::options_permission_error(),
                                     theme->parts.iconTreeAlert());
      LOG(ERROR, "Failed to read permissions.json: '%s'\n", e.what());
      permissionsTree()->setRoot(errorNode);
    }

    onPermissionsChange();
#endif
  }

  void onThemeChange()
  {
    ThemeItem* item = dynamic_cast<ThemeItem*>(themeList()->getSelectedChild());
    selectTheme()->setEnabled(item && item->canSelect());
    openThemeFolder()->setEnabled(item != nullptr);
  }

  void onSelectTheme()
  {
    ThemeItem* item = dynamic_cast<ThemeItem*>(themeList()->getSelectedChild());
    if (item)
      setUITheme(item->themeName(), true);
  }

  void setUITheme(const std::string& themeName,
                  const bool updateScaling,
                  const bool recreateVariantsFields = true)
  {
    try {
      if (themeName != m_pref.theme.selected()) {
        auto theme = skin::SkinTheme::get(this);

        // Read new scaling
        const auto newScaling = theme->readPreferredScaling(themeName);

        if (updateScaling &&
            ((newScaling.ui && newScaling.ui != m_pref.general.uiScale()) ||
             (newScaling.screen && newScaling.screen != m_pref.general.screenScale()))) {
          // Ask if the user want to adjust the Screen/UI Scaling
          const int result = ui::Alert::show(
            Strings::alerts_update_screen_ui_scaling_with_theme_values(
              themeName,
              100 * m_pref.general.screenScale(),
              100 * (newScaling.screen ? newScaling.screen : m_pref.general.screenScale()),
              100 * m_pref.general.uiScale(),
              100 * (newScaling.ui ? newScaling.ui : m_pref.general.uiScale())));

          switch (result) {
            case 1: {
              // Preferred UI Scaling factor
              if (newScaling.ui && newScaling.ui != m_pref.general.uiScale()) {
                m_pref.general.uiScale(newScaling.ui);
              }

              // Preferred Screen Scaling
              if (newScaling.screen && newScaling.screen != m_pref.general.screenScale()) {
                m_pref.general.screenScale(newScaling.screen);
              }

              selectScalingItems();
              break;
            }
            case 3:  return;
            default: break;
          }
        }

        m_pref.theme.selected(themeName);

        ui::set_theme(theme, m_pref.general.uiScale());

        ui::execute_now_or_enqueue([this] {
          updateScreenScaling();
          fillThemeFonts();
          updateFontPreviews();

          // Force to recalculate all sizes
          setBounds(gfx::Rect(0, 0, 0, 0));

          remapWindow();
          centerWindow();

          manager()->invalidate();
        });

        if (recreateVariantsFields)
          fillThemeVariants();
      }
    }
    catch (const std::exception& ex) {
      Console::showException(ex);
    }
  }

  void onOpenThemeFolder()
  {
    ThemeItem* item = dynamic_cast<ThemeItem*>(themeList()->getSelectedChild());
    if (item)
      item->openFolder();
  }

  void onExtensionChange()
  {
    ExtensionItem* item = dynamic_cast<ExtensionItem*>(extensionsList()->getSelectedChild());
    if (item && item->isInstalled()) {
      disableExtension()->setText(item->isEnabled() ? Strings::options_disable_extension() :
                                                      Strings::options_enable_extension());
      disableExtension()->processMnemonicFromText();
      disableExtension()->setEnabled(item->isEnabled() ? item->canBeDisabled() : true);
      uninstallExtension()->setEnabled(item->canBeUninstalled());
      openExtensionAbout()->setEnabled(true);
    }
    else {
      disableExtension()->setEnabled(false);
      uninstallExtension()->setEnabled(false);
      openExtensionAbout()->setEnabled(false);
    }
  }

  void onSelectExtension()
  {
    ExtensionItem* item = dynamic_cast<ExtensionItem*>(extensionsList()->getSelectedChild());
    if (item && item->isInstalled())
      item->openAbout();
  }

  void onAddExtension()
  {
    base::paths exts = { "aseprite-extension", "zip" };
    base::paths filename;
    if (!app::show_file_selector(Strings::options_add_extension_title(),
                                 "",
                                 exts,
                                 FileSelectorType::Open,
                                 filename))
      return;

    ASSERT(!filename.empty());
    installExtension(filename.front());
  }

  void installExtension(const std::string& filename)
  {
    try {
      Extensions& exts = App::instance()->extensions();

      // Get the extension information from the compressed
      // package.json file.
      ExtensionInfo info = exts.getCompressedExtensionInfo(filename);

      if (info.defaultTheme) {
        ui::Alert::show(Strings::alerts_cannot_install_default_extension());
        return;
      }
      // Check if the extension already exist
      for (auto ext : exts) {
        if (base::string_to_lower(ext->name()) != base::string_to_lower(info.name))
          continue;

        bool isDowngrade = base::Version(info.version.c_str()) <
                           base::Version(ext->version().c_str());

        // Uninstall?
        if (ui::Alert::show(Strings::alerts_update_extension(
              ext->name(),
              (isDowngrade ? Strings::alerts_update_extension_downgrade() :
                             Strings::alerts_update_extension_upgrade()),
              ext->version(),
              info.version)) != 1)
          return;

        // Uninstall old version
        if (ext->canBeUninstalled()) {
          exts.uninstallExtension(ext, DeletePluginPref::No);

          ExtensionItem* item = getItemByExtension(ext);
          if (item)
            deleteExtensionItem(item);
        }
        break;
      }

      Extension* ext = exts.installCompressedExtension(filename, info);

      // Enable extension
      exts.enableExtension(ext, true);

      // Add the new extension in the listbox
      ExtensionItem* item = new ExtensionItem(ext);
      extensionsList()->addChild(item);
      updateCategoryVisibility();
      extensionsList()->sortItems([](Widget* a, Widget* b) {
        auto aSep = dynamic_cast<ExtensionCategorySeparator*>(a);
        auto bSep = dynamic_cast<ExtensionCategorySeparator*>(b);
        auto aItem = dynamic_cast<ExtensionItem*>(a);
        auto bItem = dynamic_cast<ExtensionItem*>(b);
        auto aCat = (aSep  ? aSep->category() :
                     aItem ? aItem->category() :
                             Extension::Category::None);
        auto bCat = (bSep  ? bSep->category() :
                     bItem ? bItem->category() :
                             Extension::Category::None);
        if (aCat < bCat)
          return true;
        else if (aCat == bCat) {
          // There are no two separators with same category.
          ASSERT(!(aSep && bSep));

          if (aSep && !bSep)
            return true;
          else if (!aSep && bSep)
            return false;
          else
            return (base::compare_filenames(a->text(), b->text()) < 0);
        }
        else
          return false;
      });
      extensionsList()->layout();
      extensionsList()->selectChild(item);
    }
    catch (const std::exception& ex) {
      Console::showException(ex);
    }
  }

  void onDisableExtension()
  {
    ExtensionItem* item = dynamic_cast<ExtensionItem*>(extensionsList()->getSelectedChild());
    if (item) {
      item->enable(!item->isEnabled());
      onExtensionChange();
    }
  }

  void onUninstallExtension()
  {
    ExtensionItem* item = dynamic_cast<ExtensionItem*>(extensionsList()->getSelectedChild());
    if (!item)
      return;

    if (ui::Alert::show(Strings::alerts_uninstall_extension_warning(item->text())) != 1)
      return;

    try {
      item->uninstall();
      deleteExtensionItem(item);
    }
    catch (const std::exception& ex) {
      Console::showException(ex);
    }
  }

  void deleteExtensionItem(ExtensionItem* item)
  {
    // Remove the item from the list
    extensionsList()->removeChild(item);
    updateCategoryVisibility();
    extensionsList()->layout();
    item->deferDelete();
  }

  ExtensionItem* getItemByExtension(Extension* ext)
  {
    for (auto child : extensionsList()->children()) {
      ExtensionItem* item = dynamic_cast<ExtensionItem*>(child);
      if (item && item->extension() == ext)
        return item;
    }
    return nullptr;
  }

  void onOpenExtensionAbout()
  {
    ExtensionItem* item = dynamic_cast<ExtensionItem*>(extensionsList()->getSelectedChild());
    if (item)
      item->openAbout();
  }

#ifdef ENABLE_SCRIPTING
  void onPermissionsChange()
  {
    revokePermission()->setEnabled(false);
    allowDenyPermission()->setEnabled(false);

    auto* node = dynamic_cast<PermTreeNode*>(permissionsTree()->selected());
    if (!node)
      return;

    const auto type = node->type();
    revokePermission()->setEnabled(true);

    if ((type == PermTreeNode::Type::Permission || type == PermTreeNode::Type::Match) &&
        !node->hasChildren()) {
      allowDenyPermission()->setEnabled(true);
      const bool allowed = node->isAllowed();
      allowDenyPermission()->getItem(0)->setSelected(allowed);
      allowDenyPermission()->getItem(1)->setSelected(!allowed);
    }
    else {
      allowDenyPermission()->setSelectedItem(nullptr);
    }
  }

  void onPermissionsRightClickItem()
  {
    auto* node = dynamic_cast<PermTreeNode*>(permissionsTree()->selected());
    if (!node)
      return;

    const auto type = node->type();
    const bool canRevoke =
      (type == PermTreeNode::Type::Permission || type == PermTreeNode::Type::Match ||
       type == PermTreeNode::Type::FullAccess || type == PermTreeNode::Type::Script);
    const bool hasPath = (type == PermTreeNode::Type::Script || type == PermTreeNode::Type::Match);
    const bool canAllowDeny = ((type == PermTreeNode::Type::Permission && !node->hasChildren()) ||
                               type == PermTreeNode::Type::Match);
    Menu menu;

    MenuItem open(Strings::directory_tree_open());
    MenuItem openFolder(Strings::directory_tree_open_folder());
    MenuItem allow(Strings::options_allow());
    MenuItem deny(Strings::options_deny());
    MenuItem revoke(Strings::options_revoke());
    MenuItem aboutExtension(Strings::options_open_extension_about());

    if (hasPath) {
      menu.addChild(&open);
      menu.addChild(&openFolder);

      if (canRevoke || canAllowDeny)
        menu.addChild(new MenuSeparator);
    }
    if (canAllowDeny) {
      menu.addChild(&allow);
      menu.addChild(&deny);

      if (canRevoke)
        menu.addChild(new MenuSeparator);
    }
    if (canRevoke)
      menu.addChild(&revoke);

    if (hasPath) {
      std::string path = node->text();

      if (type == PermTreeNode::Type::Script) {
        if (!node->isExtension()) {
          path = node->script();
        }
        else {
          open.setEnabled(false);
          const auto* extension = App::instance()->extensions().find(node->text());
          ASSERT(extension);
          if (!extension)
            return;
          path = extension->path();
          menu.insertChild(0, &aboutExtension);
          menu.removeChild(&open);
          menu.removeChild(&openFolder);
          aboutExtension.Click.connect([extension] { AboutExtensionWindow::show(extension); });
        }
      }

      // Dealing with wildcards, probably fragile, but you can't do much beyond directory
      // wildcards atm unless it's manual
      if (path.size() >= 2 && path.find('*') != std::string::npos) {
        open.setEnabled(false);

        if (path.compare(path.size() - 2, 2, "/*") == 0) {
          path.erase(path.size() - 2);
        }
      }
      else {
        open.setEnabled(base::is_file(path));
      }

      open.Click.connect([path] { base::launcher::open_file(path); });
      openFolder.Click.connect([path] { base::launcher::open_folder(base::get_file_path(path)); });
    }
    if (canRevoke)
      revoke.Click.connect([this] { onRevokePermission(); });
    if (canAllowDeny) {
      const bool allowed = node->isAllowed();
      allow.setEnabled(!allowed);
      deny.setEnabled(allowed);

      allow.Click.connect([this] { onAllowDenyPermission(true); });
      deny.Click.connect([this] { onAllowDenyPermission(false); });
    }

    const auto& items = menu.children();
    if (items.empty())
      return;

    for (auto* item : items)
      item->processMnemonicFromText();

    menu.showPopup(mousePosInDisplay(), display());
  }

  void onAllowDenyPermission(bool value)
  {
    auto* node = dynamic_cast<PermTreeNode*>(permissionsTree()->selected());
    if (!node)
      return;

    const auto type = node->type();
    auto* storage = script::PermissionStorage::instance();
    switch (type) {
      case PermTreeNode::Type::Permission: {
        const auto script = static_cast<PermTreeNode*>(node->parent())->script();
        storage->set(script, node->permission(), value);
        break;
      }
      case PermTreeNode::Type::Match: {
        const auto& script = static_cast<PermTreeNode*>(node->parent()->parent())->script();
        const auto permission = static_cast<PermTreeNode*>(node->parent())->permission();
        storage->setForMatch(script, permission, node->match(), value);
        break;
      }
      default: return;
    }

    node->setIsAllowed(value);
    const auto* theme = SkinTheme::get(this);
    node->setIcon(value ? theme->parts.iconTreeCheck() : theme->parts.iconTreeStop());
    permissionsTree()->invalidate();
    onPermissionsChange();
  }

  void onRevokePermission()
  {
    const auto* node = dynamic_cast<PermTreeNode*>(permissionsTree()->selected());
    if (!node)
      return;

    const auto type = node->type();
    auto* storage = script::PermissionStorage::instance();

    switch (type) {
      case PermTreeNode::Type::Permission: {
        const auto& script = static_cast<PermTreeNode*>(node->parent())->script();
        storage->reset(script, node->permission());
        break;
      }
      case PermTreeNode::Type::Match: {
        const auto& script = static_cast<PermTreeNode*>(node->parent()->parent())->script();
        const auto permission = static_cast<PermTreeNode*>(node->parent())->permission();
        storage->reset(script, permission, node->match());
        break;
      }
      case PermTreeNode::Type::FullAccess: {
        const auto& script = static_cast<PermTreeNode*>(node->parent())->script();
        storage->setFullAccess(script, false);
        break;
      }
      case PermTreeNode::Type::Script: {
        storage->reset(node->script());
        break;
      }
    }

    permissionsTree()->setRoot(nullptr);
    loadPermissions();
  }

  void onRevokeAllPermissions(const bool askConfirmation = true)
  {
    if (askConfirmation && Alert::show(Strings::alerts_permissions_revoke_all()) != 1)
      return;

    script::PermissionStorage::instance()->reset();
    permissionsTree()->setRoot(nullptr);
    loadPermissions();
  }
#endif

  void onCelFormatChange()
  {
    auto format = gen::CelContentFormat(celFormat()->getSelectedItemIndex());
    celFormatWarning()->setVisible(format == gen::CelContentFormat::RAW_IMAGE);
    layout();
  }

  void onCursorColorType()
  {
    switch (cursorColorType()->getSelectedItemIndex()) {
      case 0:
        cursorColor()->setColor(app::Color::fromMask());
        cursorColor()->setVisible(false);
        break;
      case 1:
        cursorColor()->setColor(app::Color::fromRgb(0, 0, 0, 255));
        cursorColor()->setVisible(true);
        break;
    }
    layout();
  }

  void onResetTimelineSel()
  {
    keepSelection()->setSelected(m_pref.timeline.keepSelection.defaultValue());
    selectOnClick()->setSelected(m_pref.timeline.selectOnClick.defaultValue());
    selectOnClickWithKey()->setSelected(m_pref.timeline.selectOnClickWithKey.defaultValue());
    selectOnDrag()->setSelected(m_pref.timeline.selectOnDrag.defaultValue());
    dragAndDropFromEdges()->setSelected(m_pref.timeline.dragAndDropFromEdges.defaultValue());
  }

  void allWidgetsIn(Widget* root, WidgetsList& list)
  {
    const auto& children = root->children();
    for (auto i = children.rbegin(); i != children.rend(); ++i) {
      list.push_back(*i);
      allWidgetsIn(*i, list);
    }
  }

  void savePreSearchState()
  {
    static bool everythingPreloaded = false;
    if (!everythingPreloaded) {
      // Do all the actions that would happen when switching sections for the first to ensure things
      // like extensions are loaded and we can search them.
      loadLanguages();
      onChangeBgScope();
      onChangeGridScope();
      loadThemes();
      loadExtensions();
      loadPermissions();
      everythingPreloaded = true;
    }

    WidgetsList allWidgets;
    allWidgetsIn(this, allWidgets);
    m_preSearchDisabledFlag.reserve(allWidgets.size());

    // Using the flag instead of isEnabled() preserves the specific widget's state instead of trying
    // to find a disabled parent, etc.
    for (auto* widget : allWidgets) {
      auto searchProp = widget->getProperty(SearchTextProperty::Name);
      if (!searchProp)
        widget->setProperty(std::make_shared<SearchTextProperty>(widget, tooltipManager()));

      m_preSearchDisabledFlag.try_emplace(widget, widget->hasFlags(DISABLED));
    }
  }

  void loadPreSearchState()
  {
    if (m_preSearchDisabledFlag.empty())
      return;

    for (auto [widget, hadDisabledFlag] : m_preSearchDisabledFlag) {
      if (hadDisabledFlag)
        widget->enableFlags(DISABLED);
      else
        widget->disableFlags(DISABLED);
    }

    for (auto* item : sectionListbox()->children())
      item->setEnabled(true);

    // Necessary since we're manually poking flags
    invalidate();

    m_preSearchDisabledFlag.clear();
  }

  void onSearch()
  {
    const std::string& lowerText = base::string_to_lower(search()->text());

    if (lowerText.empty()) {
      loadPreSearchState();
      return;
    }

    if (m_preSearchDisabledFlag.empty())
      savePreSearchState();

    const MatchWords match(lowerText);
    int newIndex = -1;
    for (int i = 0; i < sectionListbox()->getItemsCount(); i++) {
      auto* item = dynamic_cast<ListItem*>(sectionListbox()->at(i));
      if (!item || item->type() == kSeparatorWidget)
        continue;

      auto* section = findChild(item->getValue().c_str());
      if (!section)
        continue;

      WidgetsList sectionWidgets;
      allWidgetsIn(section, sectionWidgets);

      std::vector<Widget*> labelsWithBuddies;
      bool activeSection = false;
      for (auto* widget : sectionWidgets) {
        // Ignore combo box items and hidden widgets (checking flag to avoid false positives with
        // things in other sections), and any widgets disabled beforehand
        if (widget->parent()->type() == kComboBoxWidget || widget->hasFlags(HIDDEN) ||
            m_preSearchDisabledFlag[widget] == true)
          continue;

        const auto& property = std::static_pointer_cast<SearchTextProperty>(
          widget->getProperty(SearchTextProperty::Name));
        if (!property)
          continue;

        const auto& text = property->text();
        if (text.empty())
          continue;

        bool highlight = match.word(text);
        if (!highlight)
          highlight = match.fuzzyWords(property->textWords(), 2);

        widget->setEnabled(highlight);

        if (widget->type() == kLabelWidget || widget->type() == kLinkLabelWidget) {
          if (static_cast<Label*>(widget)->buddy())
            labelsWithBuddies.push_back(widget);
        }

        if (highlight)
          activeSection = true;
      }

      if (activeSection) {
        for (auto* widget : labelsWithBuddies) {
          auto* label = (static_cast<Label*>(widget));
          auto* buddy = label->buddy();

          if (label->isEnabled()) {
            buddy->setEnabled(true);

            // Special case to handle ButtonSet & rows
            if (buddy->type() == kGridWidget || buddy->type() == kBoxWidget) {
              for (auto* child : buddy->children())
                child->setEnabled(true);
            }
          }
          else {
            bool isBuddyEnabled = buddy->isEnabled();
            if (buddy->type() == kGridWidget || buddy->type() == kBoxWidget) {
              isBuddyEnabled = false;
              for (const auto* child : buddy->children()) {
                if (child->isEnabled() && !child->hasFlags(HIDDEN) &&
                    (!child->text().empty() || child->type() == kComboBoxWidget)) {
                  // Any enabled direct child counts
                  isBuddyEnabled = true;
                  break;
                }
              }
            }

            label->setEnabled(isBuddyEnabled);
          }
        }
      }
      else {
        // For matching the section exactly even when we have no matches inside eg. "Experimental"
        activeSection = match(item->text());
      }

      item->setEnabled(activeSection);

      if (activeSection && newIndex == -1)
        newIndex = i;
    }

    if (newIndex >= 0 && !sectionListbox()->getSelectedChild()->isEnabled())
      sectionListbox()->selectChild(sectionListbox()->at(newIndex));
  }

  gfx::Rect gridBounds() const
  {
    return gfx::Rect(gridX()->textInt(), gridY()->textInt(), gridW()->textInt(), gridH()->textInt());
  }

  static std::string userThemeFolder()
  {
    ResourceFinder rf;
    rf.includeDataDir(skin::SkinTheme::kThemesFolderName);

#if 0 // Don't create the user folder to store themes because now we prefer extensions
    try {
      if (!base::is_directory(rf.defaultFilename()))
        base::make_all_directories(rf.defaultFilename());
    }
    catch (...) {
      // Ignore errors
    }
#endif

    return base::normalize_path(rf.defaultFilename());
  }

  static base::paths themeFolders()
  {
    ResourceFinder rf;
    rf.includeDataDir(skin::SkinTheme::kThemesFolderName);

    base::paths paths;
    while (rf.next())
      paths.push_back(base::normalize_path(rf.filename()));
    return paths;
  }

  static base::paths getUserDirPaths(const base::paths& dirNames)
  {
    ResourceFinder rf;
    for (auto& fn : dirNames)
      rf.includeUserDir(fn.c_str());

    base::paths paths;
    while (rf.next())
      paths.push_back(base::normalize_path(rf.filename()));
    return paths;
  }

  void updateCategoryVisibility()
  {
    bool visibleCategories[int(Extension::Category::Max)];
    for (auto& v : visibleCategories)
      v = false;
    for (auto w : extensionsList()->children()) {
      if (auto item = dynamic_cast<ExtensionItem*>(w)) {
        visibleCategories[int(item->category())] = true;
      }
    }
    for (auto w : extensionsList()->children()) {
      if (auto sep = dynamic_cast<ExtensionCategorySeparator*>(w))
        sep->setVisible(visibleCategories[int(sep->category())]);
    }
  }

  // Function to determine if the input extension is the default theme
  static bool isExtensionADuplicatedDefaultTheme(const Extension* e)
  {
    if (!e->isDefaultTheme())
      return false;
    auto userThemePaths = getUserDirPaths({ "extensions", skin::SkinTheme::kThemesFolderName });
    for (auto& p : userThemePaths) {
      // Has the user path (p) the same path of the extension (e->path())?
      if (std::strncmp(e->path().c_str(), p.c_str(), p.size()) == 0)
        return true;
    }
    return false;
  }

#if LAF_WINDOWS
  void onTabletAPIChange()
  {
    const bool pointerApi = tabletApiWindowsPointer()->isSelected();
    windowsPointerOptions()->setVisible(pointerApi);
    sectionTablet()->layout();
  }

  void checkIfExplorerProcNeedsRestart()
  {
    const bool changed = m_restartExplorerProc ||
                         (windowsFileExplorerThumbnailsOptionsFromRegistry() !=
                          windowsFileExplorerThumbnailsOptionsFromUI());

    winRestartExplorerProc()->setVisible(changed);
    sectionFileExplorer()->layout();
  }

  win::ThumbnailsOption windowsFileExplorerThumbnailsOptionsFromRegistry() const
  {
    return win::get_thumbnail_options("aseprite");
  }

  win::ThumbnailsOption windowsFileExplorerThumbnailsOptionsFromUI() const
  {
    win::ThumbnailsOption opts = windowsFileExplorerThumbnailsOptionsFromRegistry();
    opts.enabled = winDisplayThumbnail()->isSelected();
    opts.overlay = winDisplayLittleIcon()->isSelected();
    return opts;
  }

  void onAssociateFileType()
  {
    const std::string& ext = getExtension(winFileTypeToAssociate());
    // .ase and .aseprite files will be associated with "AsepriteFile"
    if (ext == "ase" || ext == "aseprite") {
      win::associate_file_type_with_asepritefile_class(ext);
    }
    else {
      win::add_aseprite_to_open_with_file_type(ext);
    }
  }
#endif // LAF_WINDOWS

  os::SystemRef m_system;
  Context* m_context;
  Preferences& m_pref;
  DocumentPreferences& m_globPref;
  DocumentPreferences& m_docPref;
  DocumentPreferences* m_curPref;
  int& m_curSection;
  obs::scoped_connection m_extLanguagesChanges;
  obs::scoped_connection m_extThemesChanges;
  std::string m_restoreThisTheme;
  int m_restoreScreenScaling;
  int m_restoreUIScaling;
  std::vector<os::ColorSpaceRef> m_colorSpaces;
  std::string m_templateTextForDisplayCS;
  RgbMapAlgorithmSelector m_rgbmapAlgorithmSelector;
  BestFitCriteriaSelector m_bestFitCriteriaSelector;
  SamplingSelector* m_samplingSelector = nullptr;
  ToolsetTree* m_toolsetLayout = nullptr;
  text::FontRef m_font;
  text::FontRef m_miniFont;
  std::unordered_map<Widget*, bool> m_preSearchDisabledFlag;
#if LAF_WINDOWS
  bool m_restartExplorerProc = false;
#endif // LAF_WINDOWS
};

class OptionsCommand : public Command {
public:
  OptionsCommand();

protected:
  void onLoadParams(const Params& params) override;
  void onExecute(Context* context) override;

private:
  std::string m_installExtensionFilename;
};

OptionsCommand::OptionsCommand() : Command(CommandId::Options())
{
  Preferences& preferences = Preferences::instance();

  ui::MenuBar::setExpandOnMouseover(preferences.general.expandMenubarOnMouseover());
}

void OptionsCommand::onLoadParams(const Params& params)
{
  m_installExtensionFilename = params.get("installExtension");
}

void OptionsCommand::onExecute(Context* context)
{
  static int curSection = 0;

  OptionsWindow window(context, curSection);

  // As showDialogToInstallExtension() will show an ui::Alert, we need
  // to call this function after window.openWindowInForeground(), so
  // the parent window of the alert will be our OptionsWindow (and not
  // the main window).
  window.Open.connect([&]() {
    if (!m_installExtensionFilename.empty()) {
      if (!window.showDialogToInstallExtension(this->m_installExtensionFilename)) {
        window.closeWindow(&window);
        return;
      }
    }
  });

  window.openWindowInForeground();
  if (window.ok())
    window.saveConfig();
  else
    window.restoreTheme();
}

Command* CommandFactory::createOptionsCommand()
{
  return new OptionsCommand;
}

} // namespace app
