#include "ComputerRow.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>
#include <algorithm>
#include <initializer_list>

#include "Texts.h"

namespace
{
struct Widths
{
    int name, place, status, action, settings;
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
        return Widths{text(178, {L"192.168.100.100, v10.10.10 Test"}), text(84, {PositionText(Side::Right), ThisPcText}),
                      text(126, {L"Connected, out of reach", L"Connected, 100.0 ms", NotAllowedText}),
                      button(84, {StartText(false, true), PauseText(true)}), button(74, {SettingsText})};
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
    : ip(PlainLabel(Columns().name)), place(PlainLabel(Columns().place)), status(PlainLabel(Columns().status)),
      action(Button(Columns().action)), settings(Button(Columns().settings)), m_name(PlainLabel(Columns().name))
{
    for (QLabel* text : {m_name, ip}) text->setTextInteractionFlags(Qt::TextSelectableByMouse);
    settings->setText(QString::fromWCharArray(SettingsText));

    auto* who = new QVBoxLayout;
    who->setSpacing(0);
    who->addWidget(m_name);
    who->addWidget(ip);
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 2, 0, 2);
    layout->setSpacing(Gap);
    if (address)
    {
        // The row is as high as the others.
        setMinimumHeight(ComputerRow().sizeHint().height());
        address->setFixedWidth(Columns().name + Gap + Columns().place);
        for (QWidget* w : std::initializer_list<QWidget*>{m_name, ip, place}) w->hide();
        layout->addWidget(address);
    }
    layout->addLayout(who);
    layout->addWidget(place);
    layout->addWidget(status);
    layout->addWidget(action);
    layout->addWidget(settings);
}

void ComputerRow::SetName(const QString& name)
{
    m_name->setText(m_name->fontMetrics().elidedText(name, Qt::ElideRight, m_name->width()));
    m_name->setToolTip(name.toHtmlEscaped());
    settings->setAccessibleName(QStringLiteral("Settings of ") + name);
}
