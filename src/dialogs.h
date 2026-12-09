// SCFileManager - 对话框集合
// SPDX-License-Identifier: MIT
#ifndef DIALOGS_H
#define DIALOGS_H

#include <QDialog>
#include <QVector>

#include "scm.h"

class QCheckBox;
class QComboBox;
class QLineEdit;
class QSpinBox;
class QTableWidget;
class QLabel;

// 属性对话框：只读信息加权限位修改。
class PropertiesDialog : public QDialog
{
    Q_OBJECT

public:
    explicit PropertiesDialog(const QStringList &uris, QWidget *parent = nullptr);

private Q_SLOTS:
    void applyPermissions();

private:
    QStringList m_uris;
    QCheckBox *m_perms[9] = {nullptr};
    QLabel *m_modeLabel = nullptr;
    quint32 m_mode = 0;
    QString m_firstUri;
};

// 首选项：显示、交互与默认视图。
class PreferencesDialog : public QDialog
{
    Q_OBJECT

public:
    explicit PreferencesDialog(QWidget *parent = nullptr);

Q_SIGNALS:
    void settingsChanged();

private Q_SLOTS:
    void save();

private:
    QCheckBox *m_showHidden = nullptr;
    QCheckBox *m_singleClick = nullptr;
    QCheckBox *m_confirmDelete = nullptr;
    QCheckBox *m_showSidebar = nullptr;
    QCheckBox *m_showPathBar = nullptr;
    QComboBox *m_viewMode = nullptr;
    QSpinBox *m_iconSize = nullptr;
    QComboBox *m_sortColumn = nullptr;
    QComboBox *m_sortOrder = nullptr;
};

// 批量重命名：原名称只读，新名称可编辑，右侧提供几种批量规则。
class BulkRenameDialog : public QDialog
{
    Q_OBJECT

public:
    explicit BulkRenameDialog(const QVector<Entry> &entries, QWidget *parent = nullptr);

Q_SIGNALS:
    void renameRequested(const QStringList &uris, const QStringList &newNames);

private Q_SLOTS:
    void applyRules();
    void commit();

private:
    QVector<Entry> m_entries;
    QTableWidget *m_table = nullptr;
    QLineEdit *m_find = nullptr;
    QLineEdit *m_replace = nullptr;
    QLineEdit *m_prefix = nullptr;
    QLineEdit *m_suffix = nullptr;
    QCheckBox *m_numbering = nullptr;
    QSpinBox *m_numberStart = nullptr;
    QComboBox *m_case = nullptr;
};

// 连接远程服务器：拼出 URI 后交给 GIO 挂载。
class ConnectServerDialog : public QDialog
{
    Q_OBJECT

public:
    explicit ConnectServerDialog(QWidget *parent = nullptr);

Q_SIGNALS:
    void connectRequested(const QString &uri, const QString &user, const QString &password);

private Q_SLOTS:
    void emitConnect();

private:
    QComboBox *m_scheme = nullptr;
    QLineEdit *m_host = nullptr;
    QLineEdit *m_port = nullptr;
    QLineEdit *m_path = nullptr;
    QLineEdit *m_user = nullptr;
    QLineEdit *m_password = nullptr;
};

// 关于对话框。
class AboutDialog : public QDialog
{
    Q_OBJECT

public:
    explicit AboutDialog(QWidget *parent = nullptr);
};

#endif // DIALOGS_H
