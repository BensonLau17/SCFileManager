// SCFileManager - 对话框实现
// SPDX-License-Identifier: MIT
#include "dialogs.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QTableWidget>
#include <QVBoxLayout>

#include "settings.h"

// ------------------------------------------------------------- 属性对话框 --

PropertiesDialog::PropertiesDialog(const QStringList &uris, QWidget *parent)
    : QDialog(parent)
    , m_uris(uris)
{
    setWindowTitle(uris.size() > 1 ? QStringLiteral("属性（%1 个对象）").arg(uris.size())
                                   : QStringLiteral("属性"));
    setMinimumWidth(420);

    auto *layout = new QVBoxLayout(this);
    auto *form = new QFormLayout;

    if (uris.isEmpty()) {
        return;
    }
    m_firstUri = uris.first();

    GFile *file = g_file_new_for_uri(m_firstUri.toUtf8().constData());
    GError *err = nullptr;
    GFileInfo *info = file != nullptr
                          ? g_file_query_info(file,
                                              G_FILE_ATTRIBUTE_STANDARD_DISPLAY_NAME ","
                                              G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE ","
                                              G_FILE_ATTRIBUTE_STANDARD_SIZE ","
                                              G_FILE_ATTRIBUTE_TIME_MODIFIED ","
                                              G_FILE_ATTRIBUTE_UNIX_MODE ","
                                              G_FILE_ATTRIBUTE_STANDARD_IS_SYMLINK ","
                                              G_FILE_ATTRIBUTE_STANDARD_SYMLINK_TARGET,
                                              G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, nullptr, &err)
                          : nullptr;
    if (err != nullptr) {
        g_clear_error(&err);
    }

    const Entry e = scm::entryFromInfo(info, nullptr);
    if (info != nullptr) {
        m_mode = g_file_info_get_attribute_uint32(info, G_FILE_ATTRIBUTE_UNIX_MODE);
        g_object_unref(info);
    }
    if (file != nullptr) {
        g_object_unref(file);
    }

    QString displayName = e.name;
    if (displayName.isEmpty()) {
        displayName = scm::uriBaseName(m_firstUri);
    }

    form->addRow(QStringLiteral("名称"), new QLabel(displayName, this));
    form->addRow(QStringLiteral("类型"), new QLabel(e.typeDesc, this));
    form->addRow(QStringLiteral("位置"),
                 new QLabel(scm::toDisplayPath(scm::uriParent(m_firstUri)), this));
    if (uris.size() == 1) {
        form->addRow(QStringLiteral("大小"),
                     new QLabel(e.isDir ? QStringLiteral("-")
                                        : scm::formatSize(e.size), this));
        form->addRow(QStringLiteral("修改时间"),
                     new QLabel(scm::formatTime(e.mtime), this));
        if (!e.symlinkTarget.isEmpty()) {
            form->addRow(QStringLiteral("链接到"), new QLabel(e.symlinkTarget, this));
        }
    }
    m_modeLabel = new QLabel(scm::formatMode(m_mode), this);
    form->addRow(QStringLiteral("权限"), m_modeLabel);
    layout->addLayout(form);

    if (uris.size() == 1 && m_mode != 0) {
        auto *grid = new QGridLayout;
        grid->addWidget(new QLabel(QStringLiteral("读取"), this), 0, 1);
        grid->addWidget(new QLabel(QStringLiteral("写入"), this), 0, 2);
        grid->addWidget(new QLabel(QStringLiteral("执行"), this), 0, 3);
        const char *who[] = {"所有者", "群组", "其他"};
        for (int row = 0; row < 3; ++row) {
            grid->addWidget(new QLabel(QString::fromUtf8(who[row]), this), row + 1, 0);
            for (int col = 0; col < 3; ++col) {
                const int bit = (2 - row) * 3 + (2 - col);
                auto *box = new QCheckBox(this);
                box->setChecked((m_mode >> bit) & 1);
                m_perms[row * 3 + col] = box;
                grid->addWidget(box, row + 1, col + 1);
            }
        }
        layout->addLayout(grid);

        auto *applyBtn = new QPushButton(QStringLiteral("应用权限"), this);
        connect(applyBtn, &QPushButton::clicked, this, &PropertiesDialog::applyPermissions);
        layout->addWidget(applyBtn);
    }

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::accept);
    layout->addWidget(buttons);
}

// 把九宫格复选框的状态写回 mode 位，并应用到文件。
// 属主/组/其他三行，各列读、写、执行。
void PropertiesDialog::applyPermissions()
{
    quint32 mode = 0;
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            QCheckBox *box = m_perms[row * 3 + col];
            if (box != nullptr && box->isChecked()) {
                mode |= 1u << ((2 - row) * 3 + (2 - col));
            }
        }
    }
    for (const QString &uri : m_uris) {
        GFile *file = g_file_new_for_uri(uri.toUtf8().constData());
        if (file == nullptr) {
            continue;
        }
        GError *err = nullptr;
        if (!g_file_set_attribute_uint32(file, G_FILE_ATTRIBUTE_UNIX_MODE, mode,
                                         G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, nullptr, &err)) {
            scm::log("设置权限失败: %s", err != nullptr ? err->message : "未知错误");
            g_clear_error(&err);
        }
        g_object_unref(file);
    }
    m_mode = mode;
    m_modeLabel->setText(scm::formatMode(mode));
}

// ------------------------------------------------------------- 首选项 --

PreferencesDialog::PreferencesDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(QStringLiteral("首选项"));
    setMinimumWidth(380);

    auto *layout = new QVBoxLayout(this);
    auto *form = new QFormLayout;

    m_showHidden = new QCheckBox(QStringLiteral("显示隐藏文件"), this);
    m_singleClick = new QCheckBox(QStringLiteral("单击打开项目"), this);
    m_confirmDelete = new QCheckBox(QStringLiteral("删除前确认"), this);
    m_showSidebar = new QCheckBox(QStringLiteral("显示侧边栏"), this);
    m_showPathBar = new QCheckBox(QStringLiteral("显示路径栏"), this);

    m_viewMode = new QComboBox(this);
    m_viewMode->addItem(QStringLiteral("详细列表"));
    m_viewMode->addItem(QStringLiteral("图标"));

    m_iconSize = new QSpinBox(this);
    m_iconSize->setRange(16, 96);
    m_iconSize->setSingleStep(8);

    m_sortColumn = new QComboBox(this);
    m_sortColumn->addItem(QStringLiteral("名称"));
    m_sortColumn->addItem(QStringLiteral("大小"));
    m_sortColumn->addItem(QStringLiteral("类型"));
    m_sortColumn->addItem(QStringLiteral("修改时间"));

    m_sortOrder = new QComboBox(this);
    m_sortOrder->addItem(QStringLiteral("升序"));
    m_sortOrder->addItem(QStringLiteral("降序"));

    form->addRow(m_showHidden);
    form->addRow(m_singleClick);
    form->addRow(m_confirmDelete);
    form->addRow(m_showSidebar);
    form->addRow(m_showPathBar);
    form->addRow(QStringLiteral("默认视图"), m_viewMode);
    form->addRow(QStringLiteral("图标大小"), m_iconSize);
    form->addRow(QStringLiteral("排序字段"), m_sortColumn);
    form->addRow(QStringLiteral("排序方向"), m_sortOrder);
    layout->addLayout(form);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &PreferencesDialog::save);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    m_showHidden->setChecked(Settings::showHidden());
    m_singleClick->setChecked(Settings::singleClick());
    m_confirmDelete->setChecked(Settings::confirmDelete());
    m_showSidebar->setChecked(Settings::showSidebar());
    m_showPathBar->setChecked(Settings::showPathBar());
    m_viewMode->setCurrentIndex(Settings::viewMode() == 1 ? 1 : 0);
    m_iconSize->setValue(Settings::iconSize());
    m_sortColumn->setCurrentIndex(Settings::sortColumn());
    m_sortOrder->setCurrentIndex(Settings::sortOrder() == Qt::DescendingOrder ? 1 : 0);
}

// 把首选项对话框里的勾选状态写入 Settings，并发 settingsChanged 通知主窗口。
void PreferencesDialog::save()
{
    Settings::setShowHidden(m_showHidden->isChecked());
    Settings::setSingleClick(m_singleClick->isChecked());
    Settings::setConfirmDelete(m_confirmDelete->isChecked());
    Settings::setShowSidebar(m_showSidebar->isChecked());
    Settings::setShowPathBar(m_showPathBar->isChecked());
    Settings::setViewMode(m_viewMode->currentIndex());
    Settings::setIconSize(m_iconSize->value());
    Settings::setSortColumn(m_sortColumn->currentIndex());
    Settings::setSortOrder(m_sortOrder->currentIndex() == 1 ? Qt::DescendingOrder
                                                            : Qt::AscendingOrder);
    Q_EMIT settingsChanged();
    accept();
}

// ------------------------------------------------------------- 批量重命名 --

BulkRenameDialog::BulkRenameDialog(const QVector<Entry> &entries, QWidget *parent)
    : QDialog(parent)
    , m_entries(entries)
{
    setWindowTitle(QStringLiteral("批量重命名"));
    resize(760, 520);

    auto *layout = new QVBoxLayout(this);

    auto *ruleLayout = new QGridLayout;
    m_find = new QLineEdit(this);
    m_replace = new QLineEdit(this);
    m_prefix = new QLineEdit(this);
    m_suffix = new QLineEdit(this);
    m_numbering = new QCheckBox(QStringLiteral("添加序号"), this);
    m_numberStart = new QSpinBox(this);
    m_numberStart->setRange(0, 99999);
    m_numberStart->setValue(1);
    m_case = new QComboBox(this);
    m_case->addItem(QStringLiteral("不改变大小写"));
    m_case->addItem(QStringLiteral("全部小写"));
    m_case->addItem(QStringLiteral("全部大写"));
    m_case->addItem(QStringLiteral("首字母大写"));

    ruleLayout->addWidget(new QLabel(QStringLiteral("查找"), this), 0, 0);
    ruleLayout->addWidget(m_find, 0, 1);
    ruleLayout->addWidget(new QLabel(QStringLiteral("替换为"), this), 0, 2);
    ruleLayout->addWidget(m_replace, 0, 3);
    ruleLayout->addWidget(new QLabel(QStringLiteral("前缀"), this), 1, 0);
    ruleLayout->addWidget(m_prefix, 1, 1);
    ruleLayout->addWidget(new QLabel(QStringLiteral("后缀"), this), 1, 2);
    ruleLayout->addWidget(m_suffix, 1, 3);
    ruleLayout->addWidget(m_numbering, 2, 0);
    ruleLayout->addWidget(m_numberStart, 2, 1);
    ruleLayout->addWidget(new QLabel(QStringLiteral("大小写"), this), 2, 2);
    ruleLayout->addWidget(m_case, 2, 3);
    layout->addLayout(ruleLayout);

    auto *applyBtn = new QPushButton(QStringLiteral("应用到列表"), this);
    connect(applyBtn, &QPushButton::clicked, this, &BulkRenameDialog::applyRules);
    layout->addWidget(applyBtn);

    m_table = new QTableWidget(entries.size(), 2, this);
    m_table->setHorizontalHeaderLabels({QStringLiteral("原名称"), QStringLiteral("新名称")});
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_table->verticalHeader()->setVisible(false);
    for (int i = 0; i < entries.size(); ++i) {
        auto *oldItem = new QTableWidgetItem(entries.at(i).name);
        oldItem->setFlags(oldItem->flags() & ~Qt::ItemIsEditable);
        m_table->setItem(i, 0, oldItem);
        m_table->setItem(i, 1, new QTableWidgetItem(entries.at(i).name));
    }
    layout->addWidget(m_table, 1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &BulkRenameDialog::commit);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

// 按当前规则（查找替换、前缀、后缀、序号）重算预览表第二列的新名称。
// 只改预览，不动磁盘上的文件。
void BulkRenameDialog::applyRules()
{
    const QString find = m_find->text();
    const QString replace = m_replace->text();
    const QString prefix = m_prefix->text();
    const QString suffix = m_suffix->text();
    int number = m_numberStart->value();

    for (int i = 0; i < m_table->rowCount(); ++i) {
        QString name = m_table->item(i, 0)->text();
        if (!find.isEmpty()) {
            name.replace(find, replace);
        }
        if (!prefix.isEmpty()) {
            name.prepend(prefix);
        }
        if (!suffix.isEmpty()) {
            name.append(suffix);
        }
        switch (m_case->currentIndex()) {
        case 1:
            name = name.toLower();
            break;
        case 2:
            name = name.toUpper();
            break;
        case 3:
            name = name.left(1).toUpper() + name.mid(1);
            break;
        default:
            break;
        }
        if (m_numbering->isChecked()) {
            // 序号插在扩展名之前，目录则直接追加。
            const int dot = name.lastIndexOf(QLatin1Char('.'));
            const QString num = QString::number(number++);
            if (dot > 0 && !m_entries.at(i).isDir) {
                name = name.left(dot) + QLatin1Char('_') + num + name.mid(dot);
            } else {
                name += QLatin1Char('_') + num;
            }
        }
        m_table->item(i, 1)->setText(name);
    }
}

// 执行批量重命名：逐行取新名称，跳过未改动与重名的条目，
// 最后发 renameRequested 交由主窗口实际改名。
void BulkRenameDialog::commit()
{
    QStringList uris;
    QStringList names;
    for (int i = 0; i < m_table->rowCount() && i < m_entries.size(); ++i) {
        const QString newName = m_table->item(i, 1)->text().trimmed();
        if (newName.isEmpty() || newName == m_entries.at(i).name) {
            continue;
        }
        uris.append(m_entries.at(i).uri);
        names.append(newName);
    }
    if (uris.isEmpty()) {
        accept();
        return;
    }
    Q_EMIT renameRequested(uris, names);
    accept();
}

// ------------------------------------------------------------- 连接服务器 --

ConnectServerDialog::ConnectServerDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(QStringLiteral("连接到服务器"));
    setMinimumWidth(400);

    auto *layout = new QVBoxLayout(this);
    auto *form = new QFormLayout;

    m_scheme = new QComboBox(this);
    m_scheme->addItems({QStringLiteral("sftp"), QStringLiteral("smb"), QStringLiteral("ftp"),
                        QStringLiteral("dav"), QStringLiteral("davs"), QStringLiteral("nfs")});
    m_host = new QLineEdit(this);
    m_port = new QLineEdit(this);
    m_port->setPlaceholderText(QStringLiteral("留空使用默认端口"));
    m_path = new QLineEdit(this);
    m_path->setPlaceholderText(QStringLiteral("可留空"));
    m_user = new QLineEdit(this);
    m_password = new QLineEdit(this);
    m_password->setEchoMode(QLineEdit::Password);

    form->addRow(QStringLiteral("协议"), m_scheme);
    form->addRow(QStringLiteral("服务器"), m_host);
    form->addRow(QStringLiteral("端口"), m_port);
    form->addRow(QStringLiteral("路径"), m_path);
    form->addRow(QStringLiteral("用户名"), m_user);
    form->addRow(QStringLiteral("密码"), m_password);
    layout->addLayout(form);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("连接"));
    connect(buttons, &QDialogButtonBox::accepted, this, &ConnectServerDialog::emitConnect);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

// 校验主机名非空后拼出 URI（scheme://user@host:port/路径），发 connectRequested。
void ConnectServerDialog::emitConnect()
{
    const QString host = m_host->text().trimmed();
    if (host.isEmpty()) {
        return;
    }
    QString uri = m_scheme->currentText() + QStringLiteral("://");
    const QString user = m_user->text().trimmed();
    if (!user.isEmpty()) {
        uri += user + QLatin1Char('@');
    }
    uri += host;
    const QString port = m_port->text().trimmed();
    if (!port.isEmpty()) {
        uri += QLatin1Char(':') + port;
    }
    QString path = m_path->text().trimmed();
    if (!path.isEmpty()) {
        if (!path.startsWith(QLatin1Char('/'))) {
            path.prepend(QLatin1Char('/'));
        }
        uri += path;
    }
    Q_EMIT connectRequested(uri, user, m_password->text());
    accept();
}

// ------------------------------------------------------------- 关于 --

AboutDialog::AboutDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(QStringLiteral("关于 SCFileManager"));
    setMinimumWidth(420);

    auto *layout = new QVBoxLayout(this);
    auto *title = new QLabel(QStringLiteral("<h2>SCFileManager</h2>"), this);
    title->setTextFormat(Qt::RichText);
    layout->addWidget(title);

    auto *version = new QLabel(QStringLiteral("版本 %1").arg(QLatin1String(SCM_VERSION)), this);
    layout->addWidget(version);

    auto *desc = new QLabel(
        QStringLiteral("ScienceLinux 的默认文件管理器。支持多标签页、书签、"
                       "批量重命名、文件搜索、回收站与远程共享。"),
        this);
    desc->setWordWrap(true);
    layout->addWidget(desc);

    auto *author = new QLabel(QStringLiteral("作者：刘皓宇 &lt;bensonliu@hnu.edu.cn&gt;"), this);
    author->setTextFormat(Qt::RichText);
    layout->addWidget(author);

    auto *license = new QLabel(QStringLiteral("许可证：MIT"), this);
    layout->addWidget(license);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::accept);
    layout->addWidget(buttons);
}
