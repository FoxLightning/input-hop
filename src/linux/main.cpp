#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDialog>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QVBoxLayout>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "Awake.h"
#include "Bridge.h"
#include "ClientTable.h"
#include "ComputerRow.h"
#include "Installation.h"
#include "LinuxCapture.h"
#include "LinuxClipboard.h"
#include "LinuxDesktop.h"
#include "LinuxUpdates.h"
#include "RemoteControl.h"
#include "Texts.h"
#include "Updater.h"

namespace
{
// How often and for how long to try again after a failure in the desktop.
constexpr int MaxRetries = 5, RetryPauseMs = 3000, StableMs = 60'000;

QString FromWide(const std::wstring& text) { return QString::fromStdWString(text); }

// ~/.config/InputHop/settings.ini.
class IniStore final : public SettingsStore
{
public:
    [[nodiscard]] std::wstring Read(const wchar_t* name) const override
    {
        return m_file.value(QString::fromWCharArray(name)).toString().toStdWString();
    }
    void Write(const wchar_t* name, const std::wstring& text) override
    {
        m_file.setValue(QString::fromWCharArray(name), FromWide(text));
    }

private:
    QSettings m_file{QSettings::IniFormat, QSettings::UserScope, AppName, QStringLiteral("settings")};
};

// Only networks with a gateway: this leaves out the virtual ones of Docker and of virtual machines.
std::set<std::string> NetworksWithGateway()
{
    std::set<std::string> out;
    std::ifstream routes("/proc/net/route");
    std::string line, name, destination, gateway;
    std::getline(routes, line);
    while (routes >> name >> destination >> gateway && std::getline(routes, line))
        if (destination == "00000000" && gateway != "00000000") out.insert(name);
    return out;
}

QString LocalIps()
{
    QStringList out;
    const std::set<std::string> networks = NetworksWithGateway();
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) == 0)
    {
        for (const ifaddrs* a = list; a; a = a->ifa_next)
        {
            if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET || !(a->ifa_flags & IFF_UP) || !networks.contains(a->ifa_name))
                continue;
            char ip[INET_ADDRSTRLEN]{};
            inet_ntop(AF_INET, &reinterpret_cast<const sockaddr_in*>(a->ifa_addr)->sin_addr, ip, sizeof(ip));
            out += QString::fromLatin1(ip);
        }
        freeifaddrs(list);
    }
    return out.join(QStringLiteral("   "));
}

// Other systems find a Linux computer only with this ending.
QString ComputerName()
{
    char name[256]{};
    return gethostname(name, sizeof(name) - 1) == 0 ? QString::fromUtf8(name) + QStringLiteral(".local") : QString();
}
}

class Window final : public QWidget
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "io.github.foxlightning.inputhop")
public:
    Window();
    ~Window() override { Halt(); }
    void Start();
    // After an update, when this window is gone: the arguments for the new InputHop.
    [[nodiscard]] std::optional<QStringList> Next() const { return m_next; }

public slots:
    // Also called when the program is started once more.
    Q_SCRIPTABLE void Open();

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    void AskSystem(const Key256& master);
    bool Recover(const Key256& master);
    void Halt();
    void Toggle();
    void Refuse(const QString& text, QWidget* field);
    void SwitchRole();
    void EditSettings();
    void UpdateControls();
    void TakeFocus();
    void KeepFocus(const std::function<void()>& change);
    // notice: what the system wants from the user. It needs more words than fit in the row.
    void ShowStatus(Status status, const QString& notice = {});
    void ShowComputers();
    void ShowLateText();
    void MeasurePing();
    void OnStatus(Status status);
    void ClientsChanged();
    void ShowUpdate();
    void PressUpdate();
    void Restart();

    IniStore m_store;
    LinuxDesktop m_desktop;
    LinuxCapture m_capture{m_desktop};
    // The files in the cache, and the folder where other programs see them in a place that only this user has.
    LinuxClipboard m_clipboard{
        std::filesystem::path(QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation).toStdString()) / "InputHop"
            / "Clipboard",
        std::filesystem::path(QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation).toStdString()) / "inputhop"};
    RemoteControl m_remote{m_desktop, m_store};
    Bridge m_bridge{m_desktop, m_capture, m_clipboard,
                    // Called from the thread of the connection.
                    [this](Status status) { QMetaObject::invokeMethod(this, [this, status] { OnStatus(status); }); },
                    // Later, also from the window's own thread: a button may still be in use.
                    [this] { QMetaObject::invokeMethod(this, [this] { ClientsChanged(); }, Qt::QueuedConnection); }};
    LinuxUpdates m_updates{[this] { Restart(); }};
    Updater m_updater{m_bridge, m_store, m_updates,
                      [this] { QMetaObject::invokeMethod(this, [this] { ClientsChanged(); }, Qt::QueuedConnection); }};
    QTimer m_updateTimer;
    bool m_isHost = true;
    QString m_otherCode; // The code of the role that is not shown.
    Status m_status = Status::Stopped;
    QString m_notice;
    PingStats m_ping;       // To the host.
    bool m_running = false; // Also while the desktop is asking the user.
    int m_run = 0;          // What was reported for an earlier Start does not count.
    bool m_allowed = false; // Since Start.
    int m_retries = 0;
    QElapsedTimer m_working; // Since the desktop takes input.

    QLabel* m_role = new QLabel;
    QLabel* m_roleHint = new QLabel;
    QPushButton* m_switchRole = new QPushButton;
    QLabel* m_codeLabel = new QLabel(QString::fromWCharArray(CodeLabelText));
    QLineEdit* m_code = new QLineEdit;
    QPushButton* m_newCode = new QPushButton(QString::fromWCharArray(NewCodeText));
    QLabel* m_hostLabel = new QLabel;
    // The host on the host itself. On a client only its address is known.
    ComputerRow* m_hostRow = new ComputerRow;
    QLineEdit* m_address = new QLineEdit;
    ComputerRow* m_addressRow = new ComputerRow(m_address);
    QLabel* m_problem = new QLabel;
    ClientTable* m_clients = nullptr;
    // The client has only itself in the list.
    QLabel* m_ownLabel = new QLabel(QString::fromWCharArray(ThisPcLabelText));
    ComputerRow* m_ownRow = new ComputerRow;
    QLabel* m_hint = new QLabel;
    QLabel* m_updateText = new QLabel;
    QPushButton* m_updateButton = new QPushButton;
    QPushButton* m_updateClients = new QPushButton(QString::fromWCharArray(UpdateClientsText));
    QTimer m_pingTimer;
    QMenu m_menu;
    QAction* m_menuStart = nullptr;
    QSystemTrayIcon m_tray;
    uint32_t m_lateTexts = 0; // Of which the user has heard.
    Awake m_awake;
    std::optional<QStringList> m_next;
};

Window::Window()
{
    setWindowTitle(FromWide(TitleText(false)));
    m_bridge.Host().SetList(LoadClients(m_store));
    m_clients = new ClientTable(m_bridge.Host());
    QFont bold = m_role->font();
    bold.setWeight(QFont::DemiBold);
    m_role->setFont(bold);
    for (QLabel* text : {m_problem, m_hint, m_updateText}) text->setWordWrap(true);
    m_code->setFixedWidth(m_address->minimumWidth());
    m_hostRow->place->setText(QString::fromWCharArray(ThisPcText));
    m_addressRow->settings->hide();
    m_ownRow->action->hide();

    auto* role = new QVBoxLayout;
    role->setSpacing(0);
    role->addWidget(m_role);
    role->addWidget(m_roleHint);
    auto* top = new QHBoxLayout;
    top->addLayout(role, 1);
    top->addWidget(m_switchRole);
    auto* code = new QHBoxLayout;
    code->addWidget(m_code);
    code->addWidget(m_newCode);
    code->addStretch();
    auto* updates = new QHBoxLayout;
    updates->addWidget(m_updateButton);
    updates->addWidget(m_updateClients);
    updates->addStretch();

    // In the same order and with the same distances as on Windows.
    constexpr int Margin = 16, Group = 12, Line = 4;
    auto* layout = new QVBoxLayout(this);
    layout->setSizeConstraint(QLayout::SetFixedSize);
    layout->setContentsMargins(Margin, Margin, Margin, Margin);
    layout->setSpacing(Line);
    layout->addLayout(top);
    layout->addSpacing(Group);
    layout->addWidget(m_codeLabel);
    layout->addLayout(code);
    layout->addSpacing(Group);
    layout->addWidget(m_hostLabel);
    layout->addWidget(m_hostRow);
    layout->addWidget(m_addressRow);
    layout->addWidget(m_problem);
    layout->addSpacing(Line);
    layout->addWidget(m_clients);
    layout->addWidget(m_ownLabel);
    layout->addWidget(m_ownRow);
    layout->addSpacing(Group);
    layout->addWidget(m_hint);
    layout->addWidget(m_updateText);
    layout->addLayout(updates);

    Settings s = LoadSettings(m_store);
    if (s.isHost && NormalizePairingCode(s.code).empty()) s.code = GeneratePairingCode();
    m_isHost = s.isHost;
    m_code->setText(FromWide(s.code));
    m_address->setText(FromWide(s.address));

    connect(m_switchRole, &QPushButton::clicked, this, &Window::SwitchRole);
    connect(m_newCode, &QPushButton::clicked, this, [this] { m_code->setText(FromWide(GeneratePairingCode())); });
    for (const ComputerRow* row : {m_hostRow, m_addressRow, m_ownRow})
    {
        connect(row->action, &QPushButton::clicked, this, &Window::Toggle);
        connect(row->settings, &QPushButton::clicked, this, &Window::EditSettings);
    }
    for (const ComputerRow* row : {m_hostRow, m_addressRow}) row->action->setDefault(true);
    connect(m_updateButton, &QPushButton::clicked, this, &Window::PressUpdate);
    connect(m_updateClients, &QPushButton::clicked, this, [this] { m_updater.UpdateClients(); });
    connect(&m_updateTimer, &QTimer::timeout, this, [this] { m_updater.Look(); });
    m_updateTimer.start(3600'000);
    ShowUpdate();
    m_updater.Works();
    m_updater.Look();

    m_pingTimer.setInterval(1000);
    connect(&m_pingTimer, &QTimer::timeout, this, &Window::MeasurePing);

    m_menu.addAction(QStringLiteral("Open"), this, &Window::Open);
    m_menuStart = m_menu.addAction(QString(), this, &Window::Toggle);
    m_menu.addSeparator();
    m_menu.addAction(QStringLiteral("Exit"), qApp, &QCoreApplication::quit);
    m_tray.setIcon(qApp->windowIcon());
    m_tray.setContextMenu(&m_menu);
    connect(&m_tray, &QSystemTrayIcon::activated, this,
            [this](QSystemTrayIcon::ActivationReason reason)
            {
                if (reason == QSystemTrayIcon::Trigger) Open();
            });
    m_tray.show();

    UpdateControls();
    ShowStatus(Status::Stopped);
}

void Window::Open()
{
    for (ComputerRow* row : {m_hostRow, m_ownRow})
    {
        row->SetName(ComputerName());
        row->SetIp(LocalIps());
    }
    // Otherwise Qt takes the first button, and the next Space changes the role.
    if (!focusWidget()) TakeFocus();
    showNormal();
    raise();
    activateWindow();
}

void Window::closeEvent(QCloseEvent* event)
{
    event->accept();
    if (!m_running) QCoreApplication::quit();
}

void Window::SwitchRole()
{
    Halt();
    m_isHost = !m_isHost;
    // A code created here does not fit the client: it needs the code from the host. So each role keeps its own.
    QString code = std::exchange(m_otherCode, m_code->text());
    if (m_isHost && code.isEmpty()) code = m_otherCode;
    if (m_isHost && NormalizePairingCode(code.toStdWString()).empty()) code = FromWide(GeneratePairingCode());
    m_code->setText(code);
    UpdateControls();
    ShowStatus(Status::Stopped);
}

void Window::UpdateControls()
{
    m_role->setText(QString::fromWCharArray(RoleText(m_isHost)));
    m_roleHint->setText(QString::fromWCharArray(RoleHintText(m_isHost)));
    m_switchRole->setText(QString::fromWCharArray(SwitchRoleText(m_isHost)));
    m_hostLabel->setText(QString::fromWCharArray(HostLabelText(m_isHost)));
    for (QWidget* w : std::initializer_list<QWidget*>{m_codeLabel, m_newCode, m_address}) w->setEnabled(!m_running);
    m_code->setEnabled(m_isHost || !m_running);
    m_code->setReadOnly(m_isHost);
    for (QWidget* w : std::initializer_list<QWidget*>{m_newCode, m_hostRow, m_clients}) w->setVisible(m_isHost);
    for (QWidget* w : std::initializer_list<QWidget*>{m_addressRow, m_ownLabel, m_ownRow}) w->setVisible(!m_isHost);
    // Wayland does not let a program take the mouse by itself, so here the keys work only from a client.
    m_hint->setText(m_isHost ? QStringLiteral("Ctrl+Alt+Home: from a client back to this computer\n"
                                              "Ctrl+Alt+Page Up, Ctrl+Alt+Page Down: from a client round all computers")
                             : QString::fromWCharArray(ClientHintText));
    const QString start = QString::fromWCharArray(StartText(m_isHost, m_running));
    for (const ComputerRow* row : {m_hostRow, m_addressRow}) row->action->setText(start);
    m_menuStart->setText(start);
}

// To a place where Space does nothing.
void Window::TakeFocus()
{
    if (m_isHost || !m_running) m_code->setFocus();
    else m_ownRow->setFocus();
}

// change: may hide or disable what has the focus. Then Qt gives it to the next button, after the last one to the first.
void Window::KeepFocus(const std::function<void()>& change)
{
    const QWidget* const before = focusWidget();
    change();
    if (before && (before != focusWidget() || !before->isVisibleTo(this) || !before->isEnabled())) TakeFocus();
}

void Window::ShowStatus(Status status, const QString& notice)
{
    m_status = status;
    m_notice = notice;
    m_ping = {};
    if (status == Status::Connected) m_pingTimer.start();
    else m_pingTimer.stop();
    ShowComputers();
    m_tray.setToolTip(AppName + QStringLiteral(": ") + (notice.isEmpty() ? QString::fromWCharArray(StatusText(status)) : notice));
}

void Window::ShowComputers()
{
    const std::vector<ClientState> clients = m_bridge.Host().Clients();
    const bool away = std::ranges::any_of(clients, &ClientState::active);
    // While it runs, the system is asking the user. Otherwise it has refused.
    const QString text = m_running && !m_notice.isEmpty() ? QString::fromWCharArray(NotAllowedText)
                       : m_isHost                         ? FromWide(HostText(m_status, !away))
                                                          : FromWide(ConnectionText(m_status, m_ping));
    for (const ComputerRow* row : {m_hostRow, m_addressRow}) row->status->setText(text);
    const CopyState copy = m_isHost ? m_bridge.Host().OwnCopy() : m_bridge.Clipboard().Now().state;
    for (const ComputerRow* row : {m_hostRow, m_ownRow}) row->copy->setText(FromWide(CopyText(copy)));
    const auto nameOf = [](const KnownClient& client) { return NameOf(client).toStdWString(); };
    // What the desktop cannot do is known anyway. What has just failed is news.
    QString clipboard = FromWide(CopyProblemText(copy, clients, nameOf));
    if (clipboard.isEmpty() && m_running && LoadSettings(m_store).shareClipboard)
    {
        if (!m_clipboard.Works())
            clipboard = QStringLiteral("This desktop does not let InputHop share the clipboard. KDE Plasma 6.4 and newer do.");
        else if (!m_clipboard.CanMount())
            clipboard = QStringLiteral("Files from other computers cannot be pasted here. Install the package fuse3.");
    }
    m_problem->setText(IsProblem(m_status)   ? QString::fromWCharArray(StatusText(m_status))
                       : !m_notice.isEmpty() ? m_notice
                                             : clipboard);
    KeepFocus([this] { m_clients->Refresh(); });
}

// The program that pasted did not wait for the text, and shows nothing.
void Window::ShowLateText()
{
    const SharedClipboard::Progress now = m_bridge.Clipboard().Now();
    if (now.lateTexts == std::exchange(m_lateTexts, now.lateTexts)) return;
    m_tray.showMessage(AppName, now.lateProblem == CopyProblem::None ? QString::fromWCharArray(ReadyTextText)
                                                                     : FromWide(CopyProblemText(now.lateProblem)));
}

void Window::MeasurePing()
{
    if (m_isHost) m_clients->MeasurePing();
    else m_ping = m_bridge.TakePing();
    ShowComputers();
}

void Window::OnStatus(Status status)
{
    // Reported before Stop, but arrived after it.
    if (m_running) ShowStatus(status);
}

void Window::ClientsChanged()
{
    SaveClients(m_store, m_bridge.Host().List());
    m_updater.TakeNews();
    ShowComputers();
    ShowLateText();
    ShowUpdate();
    m_awake.Set(IsGoingOn(m_bridge.Clipboard().Now().state));
}

void Window::ShowUpdate()
{
    const UpdateView view = m_updater.View();
    setWindowTitle(FromWide(TitleText(view.test)));
    // In the place of the hint.
    m_hint->setVisible(view.text.empty());
    m_updateText->setVisible(!view.text.empty());
    m_updateText->setText(FromWide(view.text));
    m_updateButton->setText(FromWide(view.button));
    KeepFocus(
        [&]
        {
            m_updateButton->setVisible(!view.button.empty());
            m_updateButton->setEnabled(view.enabled);
            m_updateClients->setVisible(view.clients);
            m_updateClients->setEnabled(view.clientsEnabled);
        });
}

// On a host another protocol needs a question: whoever still has the old one cannot connect any more.
void Window::PressUpdate()
{
    const std::vector<ClientState> clients = m_bridge.Host().Clients();
    if (m_isHost && !clients.empty() && m_updater.View().newProtocol)
    {
        QString names;
        for (const ClientState& c : clients)
            if (c.update) names += u'\n' + NameOf(c.client);
        if (!names.isEmpty()) names.prepend(QString::fromWCharArray(NotYetText));
        const QString text = FromWide(ProtocolText(m_updater.Offer(), Updater::OwnVersion())) + names
                           + QString::fromWCharArray(UpdateAnywayText);
        constexpr auto Both = QMessageBox::Yes | QMessageBox::No;
        if (QMessageBox::warning(this, AppName, text, Both, QMessageBox::No) != QMessageBox::Yes) return;
    }
    m_updater.Press();
}

// The new one shows what this one shows now.
void Window::Restart()
{
    m_next.emplace();
    if (m_running) *m_next += QStringLiteral("--tray");
    if (isVisible()) *m_next += QStringLiteral("--show");
    QCoreApplication::exit();
}

void Window::Toggle()
{
    if (!m_running) return Start();
    Halt();
    ShowStatus(Status::Stopped);
}

void Window::Start()
{
    Settings s = LoadSettings(m_store);
    s.isHost = m_isHost;
    s.code = m_code->text().toStdWString();
    s.address = m_address->text().trimmed().toStdWString();
    if (const Missing missing = FindMissing(s); missing != Missing::Nothing)
        return Refuse(QString::fromWCharArray(MissingText(missing)), missing == Missing::Code ? m_code : m_address);

    Key256 master;
    if (!DeriveMasterKey(NormalizePairingCode(s.code), master))
        return Refuse(QStringLiteral("Not enough memory to start."), m_code);
    SaveSettings(m_store, s);
    m_allowed = false;
    m_retries = 0;
    AskSystem(master);
}

// Connects only when the system has agreed: otherwise the cursor would leave the other computer and get stuck.
void Window::AskSystem(const Key256& master)
{
    m_running = true;
    UpdateControls();
    ShowStatus(Status::Stopped, QStringLiteral("Allow InputHop to use the mouse and keyboard: the system is asking."));

    const int run = ++m_run;
    // The capture calls these on its own thread.
    const auto here = [this, run](auto what)
    {
        return [this, run, what](auto... args)
        {
            QMetaObject::invokeMethod(this,
                                      [this, run, what, args...]
                                      {
                                          if (run == m_run) what(args...);
                                      });
        };
    };
    const auto onReady = here(
        [this, master]
        {
            m_allowed = true;
            m_working.start();
            m_bridge.Start(LoadSettings(m_store), master);
        });
    const auto giveUp = [this]
    {
        Halt();
        ShowStatus(Status::Stopped,
                   QStringLiteral("The system does not let InputHop use the mouse and keyboard. Press %1 to try again.")
                       .arg(QString::fromWCharArray(StartText(m_isHost, false))));
    };
    if (m_isHost) return m_capture.Open(onReady, here(giveUp));
    m_remote.Open(onReady, here(
                               [this, master, giveUp](PortalEnd end)
                               {
                                   if (end == PortalEnd::ByUser || !Recover(master)) giveUp();
                               }));
}

// The client: nobody may be there to press Connect, and its mouse is on the host. The system does not ask again.
// The host would ask, so it has to wait for the user.
bool Window::Recover(const Key256& master)
{
    if (!m_allowed) return false;
    // It has worked for a while, so this is not the same failure again.
    if (m_working.isValid() && m_working.elapsed() > StableMs) m_retries = 0;
    m_working.invalidate();
    if (m_retries == MaxRetries) return false;
    ++m_retries;

    Halt();
    m_running = true;
    UpdateControls();
    ShowStatus(Status::Stopped, QStringLiteral("The system has stopped taking input from InputHop. Trying again..."));
    QTimer::singleShot(RetryPauseMs, this,
                       [this, master, run = m_run]
                       {
                           if (run == m_run) AskSystem(master);
                       });
    return true;
}

void Window::Refuse(const QString& text, QWidget* field)
{
    // At login and from the tray menu the window is hidden.
    Open();
    QMessageBox::information(this, AppName, text);
    field->setFocus();
}

void Window::Halt()
{
    ++m_run;
    // First the connection: it still releases the held keys.
    m_bridge.Stop();
    m_capture.Close();
    m_remote.Close();
    m_running = false;
    m_pingTimer.stop();
    UpdateControls();
}

void Window::EditSettings()
{
    Settings s = LoadSettings(m_store);
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("InputHop settings"));
    auto* speed = new QLineEdit(QString::number(s.speedPercent));
    auto* autostart = new QCheckBox(QStringLiteral("Start at login"));
    autostart->setChecked(AutostartEnabled());
    // It matters only on the client.
    speed->setEnabled(!m_isHost);
    auto* updates = new QCheckBox(QString::fromWCharArray(CheckUpdatesText));
    updates->setChecked(s.checkUpdates);
    auto* clipboard = new QCheckBox(QString::fromWCharArray(ShareClipboardText));
    clipboard->setChecked(s.shareClipboard);
    auto* ahead = new QCheckBox(QString::fromWCharArray(TextAheadText));
    ahead->setChecked(s.textAhead);
    auto* aheadHint = new QLabel(QString::fromWCharArray(TextAheadHintText));
    aheadHint->setWordWrap(true);
    // Only digits: in a text, 200 000 would be 200.
    const auto number = [](int value, int most)
    {
        auto* field = new QSpinBox;
        field->setRange(1, most);
        field->setValue(value);
        return field;
    };
    auto* gigabytes = number(s.limits.gigabytes, LargestLimits.gigabytes);
    auto* files = number(s.limits.files, LargestLimits.files);
    // And these only on the host.
    for (QWidget* part : std::initializer_list<QWidget*>{ahead, aheadHint, gigabytes, files}) part->setEnabled(m_isHost);
    auto* keep = new QLineEdit(QString::number(s.keepMinutes));
    auto* leaveFree = new QLineEdit(QString::number(s.leaveFreeGb));
    auto* received = new QLabel(QString::fromStdWString(ReceivedFilesText(m_bridge.Clipboard().SizeOfFiles())));
    auto* clean = new QPushButton(QString::fromWCharArray(CleanText));
    // Otherwise Return in a field would press it.
    clean->setAutoDefault(false);
    connect(clean, &QPushButton::clicked, &dialog,
            [this, received]
            {
                m_bridge.Clipboard().CleanFiles();
                received->setText(QString::fromStdWString(CleanedText(m_bridge.Clipboard().SizeOfFiles())));
            });
    auto* channel = new QComboBox;
    for (const wchar_t* name : ChannelNames) channel->addItem(QString::fromWCharArray(name));
    channel->setCurrentIndex(s.testChannel);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    auto* form = new QFormLayout(&dialog);
    form->addRow(QStringLiteral("Cursor speed, %:"), speed);
    form->addRow(autostart);
    form->addRow(clipboard);
    form->addRow(ahead);
    form->addRow(aheadHint);
    form->addRow(QString::fromWCharArray(LimitGigabytesText), gigabytes);
    form->addRow(QString::fromWCharArray(LimitFilesText), files);
    form->addRow(QString::fromWCharArray(KeepFilesText), keep);
    form->addRow(QString::fromWCharArray(LeaveFreeText), leaveFree);
    form->addRow(received, clean);
    form->addRow(updates);
    form->addRow(QString::fromWCharArray(ChannelText), channel);
    form->addRow(buttons);
    if (dialog.exec() != QDialog::Accepted) return;

    // Read again: Start may have been pressed in the tray menu.
    s = LoadSettings(m_store);
    s.speedPercent = ParseSpeed(speed->text().toStdWString(), s.speedPercent);
    s.checkUpdates = updates->isChecked();
    s.shareClipboard = clipboard->isChecked();
    s.textAhead = ahead->isChecked();
    s.limits = {.gigabytes = gigabytes->value(), .files = files->value()};
    s.keepMinutes = ParseKeepMinutes(keep->text().toStdWString(), s.keepMinutes);
    s.leaveFreeGb = ParseLeaveFree(leaveFree->text().toStdWString(), s.leaveFreeGb);
    SaveSettings(m_store, s);
    m_bridge.Update(s);
    m_updater.SetChannel(channel->currentIndex() == 1);
    m_updater.Look();
    if (autostart->isChecked() != AutostartEnabled()) SetAutostart(autostart->isChecked());
}

int main(int argc, char** argv)
{
    // The code is in the settings: other users of this computer must not read it.
    umask(S_IRWXG | S_IRWXO);
    if (argc == 2 && std::string(argv[1]) == InstallArgument)
    {
        // Also without a desktop.
        const QCoreApplication app(argc, argv);
        const bool installed = InstallThis();
        if (installed) std::cout << "InputHop is installed. Open it from the application menu.\n";
        else std::cerr << "InputHop could not be copied to " << InstalledExe().toStdString() << ".\n";
        return installed ? 0 : 1;
    }

    // Before the rest: Qt tells the portals who is asking, and they remember the first answer.
    QApplication::setApplicationName(AppName);
    QApplication::setDesktopFileName(AppId);
    const QApplication app(argc, argv);
    QApplication::setQuitOnLastWindowClosed(false);
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/linux/io.github.foxlightning.inputhop.png")));

    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
    {
        QMessageBox::critical(nullptr, AppName, QStringLiteral("InputHop needs a desktop session with D-Bus."));
        return 1;
    }
    if (!bus.registerService(AppId))
    {
        // It is running already: show that window.
        bus.call(QDBusMessage::createMethodCall(AppId, QStringLiteral("/"), AppId, QStringLiteral("Open")));
        return 0;
    }

    int code = 0;
    std::optional<QStringList> next;
    {
        Window window;
        bus.registerObject(QStringLiteral("/"), &window, QDBusConnection::ExportScriptableSlots);
        const QStringList arguments = QApplication::arguments();
        const bool tray = arguments.contains(QStringLiteral("--tray"));
        if (tray) QTimer::singleShot(0, &window, &Window::Start);
        if (!tray || arguments.contains(QStringLiteral("--show"))) window.Open();
        code = QApplication::exec();
        next = window.Next();
    }
    if (next)
    {
        // The new one needs the name on the bus. The settings are written by now, and the connection has ended.
        bus.unregisterService(AppId);
        if (!QProcess::startDetached(InstalledExe(), *next)) return 1;
    }
    return code;
}

#include "main.moc"
