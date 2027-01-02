#include "ClientTable.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QVBoxLayout>
#include <algorithm>
#include <array>
#include <optional>

#include "ComputerRow.h"
#include "Texts.h"

namespace
{
constexpr int MaxHeight = 360;
constexpr std::array<std::optional<Side>, 5> Positions{Side::Right, Side::Left, Side::Top, Side::Bottom, std::nullopt};

QString Position(const std::optional<Side>& side) { return QString::fromWCharArray(PositionText(side)); }
}

QString NameOf(const KnownClient& client)
{
    return client.name.empty() ? QString::fromWCharArray(UnnamedText) : QString::fromStdString(client.name);
}

ClientTable::ClientTable(HostServer& host)
    : m_host(host), m_title(new QLabel), m_scroll(new QScrollArea), m_inner(new QWidget), m_list(new QVBoxLayout(m_inner))
{
    m_list->setContentsMargins(0, 0, 0, 0);
    m_list->setSpacing(0);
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
    auto* view = new ComputerRow;
    connect(view->action, &QPushButton::clicked, this,
            [this, index]
            {
                const ClientId id = m_rows[index].id;
                for (const ClientState& c : m_host.Clients())
                    if (c.client.id == id) return m_host.SetStopped(id, !c.client.stopped);
            });
    connect(view->settings, &QPushButton::clicked, this, [this, index] { Edit(ClientId{m_rows[index].id}); });
    m_list->addWidget(view);
    // At once: otherwise the size of the list does not count it yet.
    view->show();
    m_rows.emplace_back().view = view;
}

void ClientTable::RemoveRow()
{
    ComputerRow* const view = m_rows.back().view;
    m_list->removeWidget(view);
    // It may have the button that was just pressed.
    view->hide();
    view->deleteLater();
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
        ComputerRow& view = *row.view;
        view.SetName(name);
        view.SetIp(QString::fromStdWString(AddressText(c)));
        view.place->setText(Position(c.client.side));
        view.status->setText(QString::fromStdWString(ClientText(c, row.ping, anyEdge || c.client.side)));
        view.copy->setText(QString::fromStdWString(CopyText(c.copy)));
        view.action->setText(QString::fromWCharArray(PauseText(c.client.stopped)));
        view.action->setAccessibleName(view.action->text() + u' ' + name);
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
    auto* rate = new QLineEdit(QString::number(client->client.rate));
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
    form->addRow(QString::fromWCharArray(RateText), rate);
    form->addRow(buttons);
    if (dialog.exec() != QDialog::Accepted) return;
    m_host.Place(id, Positions[static_cast<size_t>(position->currentIndex())]);
    m_host.SetSwap(id, swap->isChecked());
    m_host.SetRate(id, ParseRate(rate->text().toStdWString(), DefaultRate));
}
