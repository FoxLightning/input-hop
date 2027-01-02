#pragma once
#include <QWidget>
#include <vector>

#include "HostServer.h"

class ComputerRow;
class QLabel;
class QScrollArea;
class QVBoxLayout;

QString NameOf(const KnownClient& client);

// The known clients of this host, one in each row.
class ClientTable final : public QWidget
{
public:
    explicit ClientTable(HostServer& host);
    // Something about the clients has changed.
    void Refresh();
    // Once a second while somebody is connected. Refresh shows it.
    void MeasurePing();

private:
    struct Row
    {
        ClientId id{};
        PingStats ping;
        ComputerRow* view = nullptr;
    };

    void AddRow();
    void RemoveRow();
    void Edit(const ClientId& id);

    HostServer& m_host;
    QLabel* m_title;
    QScrollArea* m_scroll;
    QWidget* m_inner;
    QVBoxLayout* m_list;
    std::vector<Row> m_rows;
};
