#pragma once

#include <QByteArray>
#include <QWidget>

#include <functional>
#include <optional>

class QLabel;
class QLineEdit;

// Covers the window until the right password is typed. Sessions keep running behind it.
class LockScreen : public QWidget {
    Q_OBJECT

public:
    using Verifier = std::function<bool(const QString& password)>;

    LockScreen(Verifier verifier, QWidget* window);

    bool tryUnlock(const QString& password);

    // Asks for a new password (twice); nullopt if cancelled.
    static std::optional<QString> askNewPassword(QWidget* parent);
    // "<salt>:<hash>" (PBKDF2-HMAC-SHA256), for the settings.
    static QString hashPassword(const QString& password);
    static bool checkPassword(const QString& password, const QString& hash);

Q_SIGNALS:
    void unlocked();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    Verifier m_verifier;
    QLineEdit* m_password;
    QLabel* m_status;
    int m_failures = 0;
};
