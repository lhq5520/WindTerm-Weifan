#pragma once

#include "wt/session/Settings.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFontComboBox;
class QLabel;
class QLineEdit;
class QSpinBox;
class QTableWidget;
class QTreeWidget;

// Edits the application settings: appearance, terminal behaviour, key bindings and SSH options.
class SettingsDialog : public QDialog {
    Q_OBJECT

public:
    explicit SettingsDialog(const wt::session::Settings& settings, QWidget* parent = nullptr);

    // The edited settings (valid after the dialog was accepted, or any time for tests).
    wt::session::Settings settings() const;
    // Key binding problems (unparsable sequences, conflicts); empty when all is well.
    QStringList keymapProblems() const;

    void accept() override;
    // Replaces the edited trigger list (tests, imports).
    void setTriggers(std::vector<wt::session::TriggerRule> triggers);

private:
    QWidget* createAppearancePage();
    QWidget* createTerminalPage();
    QWidget* createKeyboardPage();
    QWidget* createSshPage();
    QWidget* createLoggingPage();
    QWidget* createWindowPage();
    void reloadTriggers();
    void editTrigger(int index); // -1: add
    void loadKeymap(const wt::session::Keymap& keymap);
    wt::session::Keymap editedKeymap(QStringList* problems) const;
    void updateKeymapStatus();

    wt::session::Settings m_original;
    QCheckBox* m_systemFont = nullptr;
    QFontComboBox* m_font = nullptr;
    QDoubleSpinBox* m_fontSize = nullptr;
    QComboBox* m_theme = nullptr;
    QComboBox* m_cursorStyle = nullptr;
    QCheckBox* m_cursorBlink = nullptr;
    QSpinBox* m_scrollback = nullptr;
    QComboBox* m_bell = nullptr;
    QCheckBox* m_copyOnSelect = nullptr;
    QCheckBox* m_clipboardWrite = nullptr;
    QCheckBox* m_optionAsMeta = nullptr;
    QCheckBox* m_confirmClose = nullptr;
    QTableWidget* m_keys = nullptr;
    QLabel* m_keyStatus = nullptr;
    QLineEdit* m_knownHosts = nullptr;
    QCheckBox* m_logAutoStart = nullptr;
    QLineEdit* m_logDirectory = nullptr;
    QLineEdit* m_logFileName = nullptr;
    QComboBox* m_logFormat = nullptr;
    QCheckBox* m_logTimestamps = nullptr;
    QLineEdit* m_downloadDirectory = nullptr;
    QCheckBox* m_autoReceive = nullptr;
    QLineEdit* m_editor = nullptr;
    QCheckBox* m_completion = nullptr;
    QSpinBox* m_completionPrefix = nullptr;
    std::vector<wt::session::TriggerRule> m_triggers;
    QTreeWidget* m_triggerList = nullptr;
    QComboBox* m_credentialStore = nullptr;
    QSpinBox* m_vaultLock = nullptr;
    QCheckBox* m_restoreWorkspace = nullptr;
    QComboBox* m_language = nullptr;
    QComboBox* m_uiTheme = nullptr;
    QSpinBox* m_opacity = nullptr;
    QCheckBox* m_homeTab = nullptr;
    QCheckBox* m_filesOnConnect = nullptr;
    QComboBox* m_rightClick = nullptr;
    QCheckBox* m_confirmPaste = nullptr;
    QCheckBox* m_hidePointer = nullptr;
    QCheckBox* m_timestamps = nullptr;
    QCheckBox* m_brackets = nullptr;
    QCheckBox* m_syntax = nullptr;
    QCheckBox* m_freeType = nullptr;
    QSpinBox* m_lockMinutes = nullptr;
    QLabel* m_lockStatus = nullptr;
    std::string m_lockPassword;
    QLineEdit* m_searchUrl = nullptr;
};
