// SCFileManager - 标签页实现
// SPDX-License-Identifier: MIT
#include "tabpage.h"

#include <QHBoxLayout>
#include <QLineEdit>
#include <QVBoxLayout>

#include "filemodel.h"
#include "fileview.h"
#include "pathbar.h"
#include "settings.h"

// 构造一个标签页：路径栏 + 过滤框 + 视图，自带一个独立的 FileModel。
// 把视图与模型的信号转成 TabPage 的信号，由 MainWindow 统一处理。
TabPage::TabPage(QWidget *parent)
    : QWidget(parent)
    , m_model(new FileModel(this))
    , m_view(new FileView(this))
    , m_pathBar(new PathBar(this))
    , m_filter(new QLineEdit(this))
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *top = new QHBoxLayout;
    top->setContentsMargins(0, 0, 0, 0);
    top->addWidget(m_pathBar, 1);
    m_filter->setPlaceholderText(QStringLiteral("过滤当前目录"));
    m_filter->setClearButtonEnabled(true);
    m_filter->setMaximumWidth(220);
    top->addWidget(m_filter);
    layout->addLayout(top);
    layout->addWidget(m_view, 1);

    m_view->setModel(m_model);

    connect(m_pathBar, &PathBar::navigated, this, &TabPage::navigationRequested);
    connect(m_filter, &QLineEdit::textChanged, this, &TabPage::onFilterChanged);

    connect(m_view, &FileView::activated, this, &TabPage::activated);
    connect(m_view, &FileView::selectionChanged, this, &TabPage::selectionChanged);
    connect(m_view, &FileView::contextMenuRequested, this, &TabPage::contextMenuRequested);
    connect(m_view, &FileView::filesDropped, this, &TabPage::filesDropped);
    connect(m_view, &FileView::sortRequested, this, [this](int column, Qt::SortOrder order) {
        m_model->sort(column, order);
        Settings::setSortColumn(column);
        Settings::setSortOrder(order);
        Q_EMIT statusChanged();
    });

    connect(m_model, &FileModel::directoryLoaded, this, &TabPage::onDirectoryLoaded);
    connect(m_model, &FileModel::loadFailed, this, &TabPage::loadFailed);
    connect(m_model, &FileModel::renameRequested, this, &TabPage::renameRequested);

    applySettings();
}

// 按当前配置应用隐藏文件、视图模式、图标尺寸、排序与路径栏可见性。
// 配置变更后由 MainWindow 调用。
void TabPage::applySettings()
{
    m_model->setShowHidden(Settings::showHidden());
    m_view->setViewMode(Settings::viewMode() == 1 ? FileView::IconMode : FileView::DetailMode);
    m_view->setIconSize(Settings::iconSize());
    m_model->sort(Settings::sortColumn(), Settings::sortOrder());
    m_pathBar->setVisible(Settings::showPathBar());
}

// 切换到指定目录。切换时清空过滤框，避免上一个目录的过滤条件被带过来。
void TabPage::setUri(const QString &uri)
{
    m_uri = uri;
    m_filter->clear();
    m_pathBar->setUri(uri);
    m_model->setDirectory(uri);
    Q_EMIT titleChanged(displayTitle());
}

// 在 dirUri 下按 pattern 递归搜索，结果平铺进视图。标题显示搜索关键词。
void TabPage::setSearch(const QString &dirUri, const QString &pattern)
{
    m_uri = dirUri;
    m_filter->clear();
    m_pathBar->setUri(dirUri);
    m_model->setSearch(dirUri, pattern);
    Q_EMIT titleChanged(QStringLiteral("搜索：%1").arg(pattern));
}

// 当前是否处于搜索模式。
bool TabPage::isSearchMode() const
{
    return m_model->isSearchMode();
}

// 标签页标题：回收站显示“回收站”，本地根目录显示路径，其余显示目录名。
QString TabPage::displayTitle() const
{
    if (m_uri == scm::trashUri()) {
        return QStringLiteral("回收站");
    }
    const QString base = scm::uriBaseName(m_uri);
    if (base.isEmpty() || base == QLatin1String("/")) {
        return scm::toDisplayPath(m_uri);
    }
    return base;
}

// 目录加载完成：刷新状态栏与标签标题。
void TabPage::onDirectoryLoaded(const QString &uri, int count)
{
    Q_UNUSED(uri);
    Q_UNUSED(count);
    Q_EMIT statusChanged();
    Q_EMIT titleChanged(displayTitle());
}

// 过滤框内容变化：只重算可见条目，不重新枚举目录。
void TabPage::onFilterChanged(const QString &text)
{
    m_model->setNameFilter(text);
    Q_EMIT statusChanged();
}
