#include "ImportDialog.h"

#include "AppContext.h"

#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <set>

using wt::session::SessionKind;
using wt::session::SessionProfile;

ImportDialog::ImportDialog(AppContext* context, QWidget* parent)
    : QDialog(parent), m_context(context), m_list(new QTreeWidget(this)), m_warnings(new QLabel(this)) {
    setWindowTitle(tr("Import Sessions"));
    auto* layout = new QVBoxLayout(this);
    auto* hint = new QLabel(tr("Reads OpenSSH configurations, PuTTY sessions (exported .reg files), MobaXterm "
                               "(.mxtsessions), Xshell (.xsh) and SecureCRT (.ini). Passwords are not imported."),
                            this);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    m_list->setHeaderLabels({tr("Name"), tr("Target"), tr("Group"), tr("Source")});
    m_list->setRootIsDecorated(false);
    m_list->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    layout->addWidget(m_list, 1);
    m_warnings->setWordWrap(true);
    m_warnings->setTextFormat(Qt::PlainText);
    m_warnings->hide();
    layout->addWidget(m_warnings);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    auto* add = buttons->addButton(tr("Add Files..."), QDialogButtonBox::ActionRole);
    auto* import = buttons->addButton(tr("Import"), QDialogButtonBox::AcceptRole);
    import->setDefault(true);
    connect(add, &QPushButton::clicked, this, [this] {
        for (const QString& file : QFileDialog::getOpenFileNames(this, tr("Import Sessions"), QDir::homePath())) {
            addFile(file);
        }
    });
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        importChecked();
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    resize(720, 460);
}

void ImportDialog::scan(const QString& home) {
    const QString sshConfig = home + QStringLiteral("/.ssh/config");
    if (QFileInfo::exists(sshConfig)) {
        addFile(sshConfig);
    }
    const QDir putty(home + QStringLiteral("/.putty/sessions"));
    for (const QFileInfo& file : putty.entryInfoList(QDir::Files, QDir::Name)) {
        addFile(file.filePath());
    }
}

void ImportDialog::addFile(const QString& path) {
    addResult(QFileInfo(path).fileName(), wt::session::importSessionFile(path.toStdString()));
}

void ImportDialog::addResult(const QString& source, wt::session::ImportResult result) {
    for (SessionProfile& profile : result.sessions) {
        const auto& existing = m_context->sessions().profiles();
        const bool known = std::any_of(existing.begin(), existing.end(), [&](const SessionProfile& other) {
            return other.name == profile.name && other.kind == profile.kind && other.target() == profile.target();
        });
        auto* item = new QTreeWidgetItem(
            m_list, {QString::fromStdString(profile.name), QString::fromStdString(profile.target()),
                     QString::fromStdString(profile.group), known ? tr("%1 (already in the list)").arg(source) : source});
        item->setCheckState(0, known ? Qt::Unchecked : Qt::Checked);
        m_found.push_back(std::move(profile));
    }
    for (const std::string& warning : result.warnings) {
        m_warningTexts << QString::fromStdString(warning);
    }
    if (result.sessions.empty() && result.warnings.empty()) {
        m_warningTexts << tr("%1 contains no sessions").arg(source);
    }
    constexpr qsizetype kShown = 6;
    QStringList shown = m_warningTexts.mid(0, kShown);
    if (m_warningTexts.size() > kShown) {
        shown << QStringLiteral("...");
    }
    m_warnings->setText(shown.join(QLatin1Char('\n')));
    m_warnings->setToolTip(m_warningTexts.join(QLatin1Char('\n')));
    m_warnings->setVisible(!shown.isEmpty());
}

int ImportDialog::importChecked() {
    std::set<std::string> wanted;
    for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
        if (m_list->topLevelItem(i)->checkState(0) != Qt::Checked) {
            continue;
        }
        // Follow the chain of jump hosts; insert() ends a loop.
        const SessionProfile* next = &m_found[static_cast<std::size_t>(i)];
        while (next && wanted.insert(next->id).second) {
            const std::string& jump = next->ssh.proxy.jumpProfileId;
            const auto it = std::find_if(m_found.begin(), m_found.end(),
                                         [&](const SessionProfile& other) { return !jump.empty() && other.id == jump; });
            next = it == m_found.end() ? nullptr : &*it;
        }
    }
    int count = 0;
    for (const SessionProfile& profile : m_found) {
        if (wanted.count(profile.id) != 0) {
            m_context->sessions().upsert(profile);
            ++count;
        }
    }
    if (count > 0 && !m_context->saveSessions()) {
        QMessageBox::warning(this, windowTitle(), tr("Could not save sessions: %1").arg(m_context->lastError()));
    }
    return count;
}
