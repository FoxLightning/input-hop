#pragma once
#include <QWidget>

class QLabel;
class QPushButton;

// One computer in the window: who, where, what is with it, and two buttons. The columns have the same width in every row, so
// that they stand under each other. The window on Windows has the same ones.
class ComputerRow final : public QWidget
{
public:
    // address: stands in place of the name and the place, if there is one.
    explicit ComputerRow(QWidget* address = nullptr);
    void SetName(const QString& name);

    // The name comes from another computer, so all of these show plain text, not HTML.
    QLabel *ip, *place, *status;
    QPushButton *action, *settings;

    static constexpr int Gap = 6;

private:
    QLabel* m_name;
};
