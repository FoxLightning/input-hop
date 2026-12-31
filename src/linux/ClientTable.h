#pragma once
#include <QWidget>
#include <vector>

#include "HostServer.h"

class QGridLayout;
class QLabel;
class QPushButton;
class QScrollArea;

// The known clients of this host, one in each row: who, where, what is with them, and two buttons.
class ClientTable final : public QWidget
{
public:
    explicit ClientTable(HostServer& host);
    // Something about the clients has changed.
    void Refresh();
    // Once a second while somebody is connected.
    void MeasurePing();

private:
    struct Row
    {
        ClientId id{};
        PingStats ping;
        QLabel *name = nullptr, *status = nullptr;
        QPushButton *stop = nullptr, *settings = nullptr;
    };

    void AddRow();
    void RemoveRow();
    void Edit(const ClientId& id);

    HostServer& m_host;
    QLabel* m_title;
    QScrollArea* m_scroll;
    QWidget* m_inner;
    QGridLayout* m_grid;
    std::vector<Row> m_rows;
};
