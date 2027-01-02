#pragma once
#include <QWidget>

class QLabel;
class QLineEdit;
class QPushButton;

// One computer in the window: who, where, what is with it, and two buttons. The columns have the same width in every row, so
// that they stand under each other. The window on Windows has the same ones.
class ComputerRow final : public QWidget
{
public:
    // address: stands in place of the name and the place, if there is one. Without it setFocus goes to the name.
    explicit ComputerRow(QWidget* address = nullptr);
    void SetName(const QString& name);
    void SetIp(const QString& ip);

    // Plain text, not HTML.
    QLabel *place, *status, *copy;
    QPushButton *action, *settings;

    static constexpr int Gap = 6;

private:
    // For copying, so always the whole text: what does not fit can be scrolled.
    QLineEdit *m_name, *m_ip;
};
