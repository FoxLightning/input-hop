#include "ClientTable.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QVBoxLayout>
#include <algorithm>
#include <array>
#include <optional>

#include "Texts.h"

namespace
{
constexpr int NameWidth = 170, MaxHeight = 360;
constexpr std::array<std::optional<Side>, 5> Positions{Side::Right, Side::Left, Side::Top, Side::Bottom, std::nullopt};

QString NameOf(const KnownClient& client)
{
    return client.name.empty() ? QString::fromWCharArray(UnnamedText) : QString::fromStdString(client.name);
}

QString Position(const std::optional<Side>& side) { return QString::fromWCharArray(PositionText(side)); }

// The name comes from another computer: it must not be read as HTML.
QLabel* PlainLabel()
{
    auto* label = new QLabel;
    label->setTextFormat(Qt::PlainText);
    return label;
}
}

ClientTable::ClientTable(HostServer& host)
    : m_host(host), m_title(new QLabel), m_scroll(new QScrollArea), m_inner(new QWidget), m_grid(new QGridLayout(m_inner))
{
    m_grid->setContentsMargins(0, 0, 0, 0);
    m_grid->setColumnStretch(1, 1);
    m_title->setWordWrap(true);
    m_scroll->setWidget(m_inner);
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_title);
    layout->addWidget(m_scroll);
    Refresh();
}

void ClientTable::AddRow()
{
    const size_t index = m_rows.size();
    Row row;
    row.name = PlainLabel();
    row.status = PlainLabel();
    row.stop = new QPushButton;
    row.settings = new QPushButton;
    row.name->setFixedWidth(NameWidth);
    // The longest one, so that the window does not change its size.
    row.status->setMinimumWidth(row.status->fontMetrics().horizontalAdvance(QStringLiteral("Connected, out of reach")));
    row.settings->setText(QStringLiteral("Settings..."));
    // Enter belongs to the button that starts the host.
    row.stop->setAutoDefault(false);
    row.settings->setAutoDefault(false);
    connect(row.stop, &QPushButton::clicked, this,
            [this, index]
            {
                const ClientId id = m_rows[index].id;
                for (const ClientState& c : m_host.Clients())
                    if (c.client.id == id) return m_host.SetStopped(id, !c.client.stopped);
            });
    connect(row.settings, &QPushButton::clicked, this, [this, index] { Edit(ClientId{m_rows[index].id}); });
    int column = 0;
    for (QWidget* w : std::initializer_list<QWidget*>{row.name, row.status, row.stop, row.settings})
    {
        m_grid->addWidget(w, static_cast<int>(index), column++);
        // At once: otherwise the size of the list does not count it yet.
        w->show();
    }
    m_rows.push_back(row);
}

void ClientTable::RemoveRow()
{
    const Row& row = m_rows.back();
    for (QWidget* w : std::initializer_list<QWidget*>{row.name, row.status, row.stop, row.settings})
    {
        m_grid->removeWidget(w);
        // It may be the button that was just pressed.
        w->hide();
        w->deleteLater();
    }
    m_rows.pop_back();
}

void ClientTable::Refresh()
{
    const std::vector<ClientState> clients = m_host.Clients();
    const size_t before = m_rows.size();
    while (m_rows.size() < clients.size()) AddRow();
    while (m_rows.size() > clients.size()) RemoveRow();

    // Wayland does not let InputHop take the mouse by itself, so the way to a Manual client begins at an edge.
    const bool anyEdge = std::ranges::any_of(clients, [](const ClientState& c)
                                             { return c.connected && !c.client.stopped && c.client.side.has_value(); });
    for (size_t i = 0; i < clients.size(); ++i)
    {
        const ClientState& c = clients[i];
        Row& row = m_rows[i];
        if (row.id != c.client.id) row.ping = {};
        row.id = c.client.id;
        const QString name = NameOf(c.client);
        row.name->setText(row.name->fontMetrics().elidedText(name, Qt::ElideRight, NameWidth) + u'\n'
                          + QString::fromStdWString(PlaceText(c)));
        row.name->setToolTip(name.toHtmlEscaped());
        row.status->setText(QString::fromStdWString(ClientText(c, row.ping, anyEdge || c.client.side)));
        row.stop->setText(QString::fromWCharArray(PauseText(c.client.stopped)));
        row.stop->setAccessibleName(row.stop->text() + u' ' + name);
        row.settings->setAccessibleName(QStringLiteral("Settings of ") + name);
    }
    m_title->setText(QString::fromWCharArray(ClientsTitle(clients.empty())));
    m_scroll->setVisible(!clients.empty());
    if (before == clients.size()) return;
    const QSize size = m_inner->sizeHint();
    m_scroll->setFixedHeight(std::min(size.height(), MaxHeight));
    m_scroll->setMinimumWidth(size.width() + (size.height() > MaxHeight ? m_scroll->verticalScrollBar()->sizeHint().width() : 0));
}

void ClientTable::MeasurePing()
{
    for (Row& row : m_rows) row.ping = m_host.TakePing(row.id);
    Refresh();
}

void ClientTable::Edit(const ClientId& id)
{
    const std::vector<ClientState> clients = m_host.Clients();
    const auto client = std::ranges::find_if(clients, [&](const ClientState& c) { return c.client.id == id; });
    if (client == clients.end()) return;

    QDialog dialog(window());
    dialog.setWindowTitle(NameOf(client->client));
    auto* position = new QComboBox;
    for (const std::optional<Side>& side : Positions)
    {
        QString text = Position(side);
        for (const ClientState& other : clients)
            if (side && other.client.side == side && other.client.id != id)
                text += QStringLiteral(" (swap with %1)").arg(NameOf(other.client));
        position->addItem(text);
        if (client->client.side == side) position->setCurrentIndex(position->count() - 1);
    }
    auto* hint = new QLabel(QString::fromWCharArray(ManualText)
                            + QStringLiteral(" On a Linux host they work only while the cursor is on a client."));
    hint->setWordWrap(true);
    auto* swap = new QCheckBox(QString::fromWCharArray(SwapText));
    swap->setChecked(client->client.swapCtrlAndWin);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    const QPushButton* forget = buttons->addButton(QStringLiteral("Forget"), QDialogButtonBox::DestructiveRole);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(forget, &QPushButton::clicked, &dialog,
            [&]
            {
                if (m_host.Forget(id)) return dialog.reject();
                QMessageBox::information(&dialog, QStringLiteral("InputHop"), QString::fromWCharArray(StillConnectedText));
            });
    auto* form = new QFormLayout(&dialog);
    form->addRow(QStringLiteral("Position:"), position);
    form->addRow(hint);
    form->addRow(swap);
    form->addRow(buttons);
    if (dialog.exec() != QDialog::Accepted) return;
    m_host.Place(id, Positions[static_cast<size_t>(position->currentIndex())]);
    m_host.SetSwap(id, swap->isChecked());
}
