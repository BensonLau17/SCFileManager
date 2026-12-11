// SCFileManager - 路径栏实现
// SPDX-License-Identifier: MIT
#include "pathbar.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QToolButton>

#include "scm.h"

namespace {

struct Crumb {
    QString label;
    QString uri;
};

// 自下而上收集各级父目录，再反转成从根到叶的顺序。
QVector<Crumb> buildCrumbs(const QString &uri)
{
    QVector<Crumb> crumbs;
    GFile *f = g_file_new_for_uri(uri.toUtf8().constData());
    while (f != nullptr) {
        char *base = g_file_get_basename(f);
        char *full = g_file_get_uri(f);
        QString label = QString::fromUtf8(base != nullptr ? base : "");
        if (label.isEmpty() || label == QLatin1String("/")) {
            // 根节点：本地文件系统显示 “/”，远程显示 scheme://host。
            label = QString::fromUtf8(full != nullptr ? full : "/");
            if (label.startsWith(QLatin1String("file://"))) {
                label = QStringLiteral("/");
            } else if (label.endsWith(QLatin1String("/"))) {
                label.chop(1);
            }
        }
        crumbs.prepend({label, QString::fromUtf8(full != nullptr ? full : "")});
        g_free(base);
        g_free(full);
        GFile *parent = g_file_get_parent(f);
        g_object_unref(f);
        f = parent;
    }
    if (crumbs.isEmpty()) {
        crumbs.append({uri, uri});
    }
    return crumbs;
}

} // namespace

// 构造路径栏：面包屑区域与路径输入框叠放，同一时刻只显示一个。
PathBar::PathBar(QWidget *parent)
    : QWidget(parent)
    , m_layout(new QHBoxLayout(this))
    , m_crumbArea(new QWidget(this))
    , m_crumbLayout(new QHBoxLayout(m_crumbArea))
    , m_edit(new QLineEdit(this))
{
    m_layout->setContentsMargins(4, 2, 4, 2);
    m_layout->setSpacing(0);
    m_crumbLayout->setContentsMargins(0, 0, 0, 0);
    m_crumbLayout->setSpacing(2);
    m_layout->addWidget(m_crumbArea, 1);
    // 面包屑空白处的单击要落到 PathBar 上才能进入输入态，
    // 按钮等子控件不受影响，仍各自接收自己的事件。
    m_crumbArea->setAttribute(Qt::WA_TransparentForMouseEvents);

    m_edit->setVisible(false);
    m_edit->setClearButtonEnabled(true);
    m_edit->setPlaceholderText(QStringLiteral("输入路径或 URI，回车跳转"));
    m_layout->addWidget(m_edit, 1);

    m_edit->installEventFilter(this);
    connect(m_edit, &QLineEdit::returnPressed, this, &PathBar::commitEdit);
    connect(m_edit, &QLineEdit::editingFinished, this, [this]() {
        if (m_edit->isVisible()) {
            endEdit();
        }
    });
}

// 切换当前路径并重建面包屑。正在编辑时先退出编辑态。
void PathBar::setUri(const QString &uri)
{
    m_uri = uri;
    if (m_edit->isVisible()) {
        endEdit();
    }
    rebuild();
}

// 重建面包屑按钮：逐级列出从根到当前目录的每一层，中间插 › 分隔。
// 旧按钮用 deleteLater 释放，避免在信号处理过程中析构自身。
void PathBar::rebuild()
{
    while (QLayoutItem *item = m_crumbLayout->takeAt(0)) {
        if (QWidget *w = item->widget()) {
            w->deleteLater();
        }
        delete item;
    }

    const QVector<Crumb> crumbs = buildCrumbs(m_uri);
    for (int i = 0; i < crumbs.size(); ++i) {
        auto *btn = new QToolButton(m_crumbArea);
        btn->setText(crumbs.at(i).label);
        btn->setToolTip(scm::toDisplayPath(crumbs.at(i).uri));
        btn->setAutoRaise(true);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setToolButtonStyle(Qt::ToolButtonTextOnly);
        const QString target = crumbs.at(i).uri;
        connect(btn, &QToolButton::clicked, this, [this, target]() {
            Q_EMIT navigated(target);
        });
        m_crumbLayout->addWidget(btn);

        if (i + 1 < crumbs.size()) {
            auto *sep = new QToolButton(m_crumbArea);
            sep->setText(QStringLiteral("›"));
            sep->setAutoRaise(true);
            sep->setEnabled(false);
            sep->setToolButtonStyle(Qt::ToolButtonTextOnly);
            m_crumbLayout->addWidget(sep);
        }
    }
    m_crumbLayout->addStretch(1);
}

// 进入路径输入态：隐藏面包屑，填入当前路径并全选，方便直接改写。
void PathBar::beginEdit()
{
    m_crumbArea->setVisible(false);
    m_edit->setVisible(true);
    m_edit->setText(scm::toDisplayPath(m_uri));
    m_edit->selectAll();
    m_edit->setFocus();
}

// 退出路径输入态，回到面包屑显示。
void PathBar::endEdit()
{
    m_edit->setVisible(false);
    m_crumbArea->setVisible(true);
}

// 当前是否处于路径输入态。
bool PathBar::isEditing() const
{
    return m_edit->isVisible();
}

// 提交输入的路径。空输入只退出编辑态，不触发跳转。
void PathBar::commitEdit()
{
    const QString text = m_edit->text().trimmed();
    if (text.isEmpty()) {
        endEdit();
        return;
    }
    endEdit();
    Q_EMIT navigated(scm::toUri(text));
}

// 单击面包屑空白处进入输入态，与 Windows 文件管理器的地址栏一致。
// 点击在按钮上时事件由按钮消费，不会走到这里。
void PathBar::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && !isEditing()) {
        beginEdit();
        return;
    }
    QWidget::mousePressEvent(event);
}

// 双击路径栏同样进入输入态。
void PathBar::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (!isEditing()) {
        beginEdit();
    }
    QWidget::mouseDoubleClickEvent(event);
}

// 地址输入框内按 Esc 取消编辑，不触发跳转。
bool PathBar::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_edit && event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_Escape) {
            endEdit();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}
