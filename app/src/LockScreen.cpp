#include "LockScreen.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEvent>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageAuthenticationCode>
#include <QPainter>
#include <QPushButton>
#include <QRandomGenerator>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

LockScreen::LockScreen(Verifier verifier, QWidget* window)
    : QWidget(window), m_verifier(std::move(verifier)), m_password(new QLineEdit(this)), m_status(new QLabel(this)) {
    setObjectName(QStringLiteral("lockScreen"));
    setFocusPolicy(Qt::StrongFocus);
    auto* title = new QLabel(tr("%1 is locked").arg(QApplication::applicationDisplayName()), this);
    QFont font = title->font();
    font.setPointSizeF(font.pointSizeF() * 1.6);
    title->setFont(font);
    title->setAlignment(Qt::AlignCenter);
    m_password->setEchoMode(QLineEdit::Password);
    m_password->setPlaceholderText(tr("Password"));
    m_password->setMaximumWidth(280);
    m_password->setObjectName(QStringLiteral("lockPassword"));
    auto* unlock = new QPushButton(tr("Unlock"), this);
    m_status->setAlignment(Qt::AlignCenter);
    auto* layout = new QVBoxLayout(this);
    layout->addStretch(2);
    layout->addWidget(title, 0, Qt::AlignCenter);
    layout->addWidget(m_password, 0, Qt::AlignCenter);
    layout->addWidget(unlock, 0, Qt::AlignCenter);
    layout->addWidget(m_status, 0, Qt::AlignCenter);
    layout->addStretch(3);
    connect(m_password, &QLineEdit::returnPressed, this, [this] { tryUnlock(m_password->text()); });
    connect(unlock, &QPushButton::clicked, this, [this] { tryUnlock(m_password->text()); });
    window->installEventFilter(this);
    setGeometry(window->rect());
    show();
    raise();
    m_password->setFocus();
    qApp->installEventFilter(this);
}

namespace {

QByteArray derive(const QString& password, const QByteArray& salt) {
    // PBKDF2 with one block of output.
    QMessageAuthenticationCode mac(QCryptographicHash::Sha256, password.toUtf8());
    mac.addData(salt + QByteArray("\0\0\0\1", 4));
    QByteArray round = mac.result();
    QByteArray key = round;
    for (int i = 1; i < 100000; ++i) {
        mac.reset();
        mac.addData(round);
        round = mac.result();
        for (qsizetype byte = 0; byte < key.size(); ++byte) {
            key[byte] = static_cast<char>(key[byte] ^ round[byte]);
        }
    }
    return key;
}

} // namespace

std::optional<QString> LockScreen::askNewPassword(QWidget* parent) {
    QDialog dialog(parent);
    dialog.setWindowTitle(tr("Lock Screen Password"));
    auto* form = new QFormLayout(&dialog);
    auto* note = new QLabel(tr("Choose a password that unlocks the window."), &dialog);
    auto* first = new QLineEdit(&dialog);
    auto* second = new QLineEdit(&dialog);
    first->setEchoMode(QLineEdit::Password);
    second->setEchoMode(QLineEdit::Password);
    form->addRow(note);
    form->addRow(tr("Password:"), first);
    form->addRow(tr("Repeat:"), second);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    QPushButton* ok = buttons->button(QDialogButtonBox::Ok);
    ok->setEnabled(false);
    auto check = [=] { ok->setEnabled(!first->text().isEmpty() && first->text() == second->text()); };
    connect(first, &QLineEdit::textChanged, &dialog, check);
    connect(second, &QLineEdit::textChanged, &dialog, check);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) {
        return std::nullopt;
    }
    return first->text();
}

QString LockScreen::hashPassword(const QString& password) {
    QByteArray salt(16, '\0');
    for (char& byte : salt) {
        byte = static_cast<char>(QRandomGenerator::system()->generate());
    }
    return QString::fromLatin1(salt.toHex() + ':' + derive(password, salt).toHex());
}

bool LockScreen::checkPassword(const QString& password, const QString& hash) {
    const QList<QByteArray> parts = hash.toLatin1().split(':');
    return parts.size() == 2 && derive(password, QByteArray::fromHex(parts[0])) == QByteArray::fromHex(parts[1]);
}

bool LockScreen::tryUnlock(const QString& password) {
    if (!m_password->isEnabled()) {
        return false; // still waiting after wrong attempts
    }
    m_password->clear();
    if (m_verifier(password)) {
        qApp->removeEventFilter(this);
        hide();
        Q_EMIT unlocked();
        deleteLater();
        return true;
    }
    ++m_failures;
    m_status->setText(tr("Wrong password"));
    if (m_failures >= 3) { // slow down guessing
        m_password->setEnabled(false);
        QTimer::singleShot(std::min(30, 1 << (m_failures - 3)) * 1000, this, [this] {
            m_password->setEnabled(true);
            m_password->setFocus();
        });
    }
    return false;
}

bool LockScreen::eventFilter(QObject* watched, QEvent* event) {
    if (watched == parent() && event->type() == QEvent::Resize) {
        setGeometry(parentWidget()->rect());
        raise();
        return false;
    }
    // Nothing behind the lock screen gets keys, clicks or shortcuts, whatever has the focus; the
    // same goes for the application's other windows (floating docks).
    switch (event->type()) {
    case QEvent::Shortcut:
    case QEvent::ShortcutOverride:
    case QEvent::KeyPress:
    case QEvent::KeyRelease:
    case QEvent::InputMethod:
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonDblClick:
    case QEvent::Drop: {
        if (event->type() == QEvent::Shortcut) {
            return true;
        }
        auto* widget = qobject_cast<QWidget*>(watched);
        if (widget && widget != this && !isAncestorOf(widget)) {
            if (m_password->isEnabled()) {
                m_password->setFocus();
            }
            return true;
        }
        break;
    }
    default: break;
    }
    return QWidget::eventFilter(watched, event);
}

void LockScreen::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(), palette().window());
}
