#include "ComputerRow.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>
#include <algorithm>
#include <initializer_list>

#include "Texts.h"

namespace
{
struct Widths
{
    int name, place, status, copy, action, settings;
};

// As on Windows, or more if the font of this desktop needs it.
const Widths& Columns()
{
    static const Widths widths = []
    {
        const QLabel label;
        const auto text = [&](int least, std::initializer_list<const wchar_t*> longest)
        {
            for (const wchar_t* t : longest)
                least = std::max(least, label.fontMetrics().horizontalAdvance(QString::fromWCharArray(t)));
            return least;
        };
        const auto button = [](int least, std::initializer_list<const wchar_t*> longest)
        {
            for (const wchar_t* t : longest) least = std::max(least, QPushButton(QString::fromWCharArray(t)).sizeHint().width());
            return least;
        };
        return Widths{text(178, {L"192.168.100.100, v10.10.10 Test"}),
                      text(84, {PositionText(Side::Right), ThisPcText}),
                      text(126, {L"Connected, out of reach", L"Connected, 100.0 ms", NotAllowedText}),
                      text(172, {LongestCopyText}),
                      button(84, {StartText(false, true), PauseText(true)}),
                      button(74, {SettingsText})};
    }();
    return widths;
}

QLabel* PlainLabel(int width)
{
    auto* label = new QLabel;
    label->setTextFormat(Qt::PlainText);
    label->setFixedWidth(width);
    return label;
}

// Looks like a label.
QLineEdit* Selectable(int width)
{
    auto* field = new QLineEdit;
    field->setReadOnly(true);
    field->setFrame(false);
    // Against the two pixels that Qt leaves there.
    field->setTextMargins(-2, 0, -2, 0);
    QPalette colors = field->palette();
    colors.setColor(QPalette::Base, Qt::transparent);
    field->setPalette(colors);
    // Only the mouse goes there. Tab goes from button to button.
    field->setFocusPolicy(Qt::ClickFocus);
    field->setFixedWidth(width);
    return field;
}

// The same text again would take the selection away, and the rows are written every second.
void Show(QLineEdit* field, const QString& text)
{
    if (field->text() == text) return;
    field->setText(text);
    field->setCursorPosition(0);
    field->setToolTip(text.toHtmlEscaped());
}

QPushButton* Button(int width)
{
    auto* button = new QPushButton;
    button->setFixedWidth(width);
    // Enter belongs to the button that starts the host.
    button->setAutoDefault(false);
    // The others stay in their columns without it.
    QSizePolicy policy = button->sizePolicy();
    policy.setRetainSizeWhenHidden(true);
    button->setSizePolicy(policy);
    return button;
}
}

ComputerRow::ComputerRow(QWidget* address)
    : place(PlainLabel(Columns().place)), status(PlainLabel(Columns().status)), copy(PlainLabel(Columns().copy)),
      action(Button(Columns().action)), settings(Button(Columns().settings)), m_name(Selectable(Columns().name)),
      m_ip(Selectable(Columns().name))
{
    settings->setText(QString::fromWCharArray(SettingsText));
    setFocusProxy(m_name);

    auto* who = new QVBoxLayout;
    who->setSpacing(0);
    who->addWidget(m_name);
    who->addWidget(m_ip);
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 2, 0, 2);
    layout->setSpacing(Gap);
    if (address)
    {
        // The row is as high as the others.
        setMinimumHeight(ComputerRow().sizeHint().height());
        address->setFixedWidth(Columns().name + Gap + Columns().place);
        for (QWidget* w : std::initializer_list<QWidget*>{m_name, m_ip, place}) w->hide();
        layout->addWidget(address);
    }
    layout->addLayout(who);
    layout->addWidget(place);
    layout->addWidget(status);
    layout->addWidget(copy);
    layout->addWidget(action);
    layout->addWidget(settings);
}

void ComputerRow::SetName(const QString& name)
{
    Show(m_name, name);
    settings->setAccessibleName(QStringLiteral("Settings of ") + name);
}

void ComputerRow::SetIp(const QString& ip) { Show(m_ip, ip); }
