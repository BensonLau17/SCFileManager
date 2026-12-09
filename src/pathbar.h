// SCFileManager - 路径栏（面包屑 + 地址输入）
// SPDX-License-Identifier: MIT
#ifndef PATHBAR_H
#define PATHBAR_H

#include <QLineEdit>
#include <QWidget>

class QHBoxLayout;
class QToolButton;

// 面包屑导航。双击空白处或按 Ctrl+L 切换成地址输入框。
class PathBar : public QWidget
{
    Q_OBJECT

public:
    explicit PathBar(QWidget *parent = nullptr);

    void setUri(const QString &uri);
    QString uri() const { return m_uri; }

    void beginEdit();
    void endEdit();
    bool isEditing() const;

Q_SIGNALS:
    void navigated(const QString &uri);

protected:
    void mouseDoubleClickEvent(QMouseEvent *event) override;

private:
    void rebuild();
    void commitEdit();

    QString m_uri;
    QHBoxLayout *m_layout = nullptr;
    QWidget *m_crumbArea = nullptr;
    QHBoxLayout *m_crumbLayout = nullptr;
    QLineEdit *m_edit = nullptr;
};

#endif // PATHBAR_H
