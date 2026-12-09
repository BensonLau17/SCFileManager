// SCFileManager - 单个标签页
// SPDX-License-Identifier: MIT
#ifndef TABPAGE_H
#define TABPAGE_H

#include <QWidget>

#include "scm.h"

class FileModel;
class FileView;
class PathBar;
class QLineEdit;

// 一个标签页 = 路径栏 + 视图 + 过滤框。
class TabPage : public QWidget
{
    Q_OBJECT

public:
    explicit TabPage(QWidget *parent = nullptr);

    FileModel *model() const { return m_model; }
    FileView *view() const { return m_view; }
    PathBar *pathBar() const { return m_pathBar; }

    QString uri() const { return m_uri; }
    void setUri(const QString &uri);
    void setSearch(const QString &dirUri, const QString &pattern);
    bool isSearchMode() const;

    void applySettings();

Q_SIGNALS:
    void activated(const QString &uri, bool isDir);
    void selectionChanged();
    void contextMenuRequested(const QPoint &globalPos);
    void filesDropped(const QStringList &uris, const QString &targetUri, Qt::DropAction action);
    void statusChanged();
    void titleChanged(const QString &title);
    void loadFailed(const QString &uri, const QString &message);
    void renameRequested(const QString &uri, const QString &newName);
    void navigationRequested(const QString &uri);

private Q_SLOTS:
    void onDirectoryLoaded(const QString &uri, int count);
    void onFilterChanged(const QString &text);

private:
    QString displayTitle() const;

    QString m_uri;
    FileModel *m_model = nullptr;
    FileView *m_view = nullptr;
    PathBar *m_pathBar = nullptr;
    QLineEdit *m_filter = nullptr;
};

#endif // TABPAGE_H
