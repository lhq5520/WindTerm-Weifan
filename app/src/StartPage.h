#pragma once

#include "wt/session/SessionProfile.h"

#include <QWidget>

class AppContext;
class QGridLayout;
class QLabel;
class QLineEdit;

// The first tab: connect quickly, start something new, or open a session used lately.
class StartPage : public QWidget {
    Q_OBJECT

public:
    explicit StartPage(AppContext* context, QWidget* parent = nullptr);

    QLineEdit* address() const { return m_address; }
    int sessionCount() const { return m_count; }

Q_SIGNALS:
    void connectRequested(const QString& address);
    void localShellRequested();
    void newSessionRequested();
    void importRequested();
    void filesRequested();
    void openRequested(const wt::session::SessionProfile& profile);

private:
    void reload();

    static constexpr int kMaxSessions = 9;
    static constexpr int kColumns = 3;

    AppContext* m_context; // outlives the page
    QLineEdit* m_address;
    QLabel* m_heading;
    QLabel* m_empty;
    QGridLayout* m_sessions;
    int m_count = 0;
};
