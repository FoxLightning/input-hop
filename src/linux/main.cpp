#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QStandardPaths>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QVBoxLayout>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fstream>
#include <set>
#include <string>

#include "Bridge.h"
#include "ClientTable.h"
#include "LinuxCapture.h"
#include "LinuxDesktop.h"
#include "RemoteControl.h"
#include "Texts.h"
#include "Updater.h"

namespace
{
// Also the name of the .desktop file: this is how the desktop finds the name and the icon for its questions.
const QString AppId = QStringLiteral("io.github.foxlightning.inputhop");
const QString AppName = QStringLiteral("InputHop");
constexpr int FieldWidth = 400;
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

// The package can only be installed by the user, so this is only for the news.
class LinuxUpdates final : public UpdateSystem
{
public:
    [[nodiscard]] std::string Package() const override { return {}; }
    void Fetch(const std::string& url, std::function<void(std::string)> done) override
    {
        QNetworkRequest request(QUrl(QString::fromStdString(url)));
        request.setTransferTimeout();
        QNetworkReply* const reply = m_web.get(request);
        QObject::connect(reply, &QNetworkReply::finished, reply,
                         [reply, done = std::move(done)]
                         {
                             reply->deleteLater();
                             done(reply->error() == QNetworkReply::NoError ? reply->readAll().toStdString() : std::string());
                         });
    }
    bool Install(const std::string& /*package*/) override { return false; }
    void OpenPage(const std::string& url) override { QDesktopServices::openUrl(QUrl(QString::fromStdString(url))); }

private:
    QNetworkAccessManager m_web;
};

QString AutostartPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::ConfigLocation) + QStringLiteral("/autostart/") + AppId
         + QStringLiteral(".desktop");
}

bool AutostartEnabled() { return QFile::exists(AutostartPath()); }

void SetAutostart(bool enable)
{
    QFile file(AutostartPath());
    if (!enable)
    {
        file.remove();
        return;
    }
    QDir().mkpath(QFileInfo(file).path());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return;
    // In this format a quoted path needs a backslash before these characters, and the file itself needs one more.
    QString exe = QCoreApplication::applicationFilePath();
    for (const char c : {'\\', '"', '`', '$'}) exe.replace(QLatin1Char(c), QStringLiteral("\\\\") + QLatin1Char(c));
    exe.replace(u'%', QStringLiteral("%%"));
    file.write(QStringLiteral("[Desktop Entry]\nType=Application\nName=%1\nIcon=%2\nExec=\"%3\" --tray\n")
                   .arg(AppName, AppId, exe)
                   .toUtf8());
}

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

public slots:
    // Also called when the program is started once more.
    Q_SCRIPTABLE void Open();

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    [[nodiscard]] bool HostSelected() const { return m_hostRole->isChecked(); }
    void AskSystem(const Key256& master);
    bool Recover(const Key256& master);
    void Halt();
    void Toggle();
    void Refuse(const QString& text, QWidget* field);
    void ChangeRole();
    void EditSettings();
    void UpdateControls();
    void ShowStatus(const QString& text);
    void OnStatus(Status status);
    void ClientsChanged();
    void ShowUpdate();

    IniStore m_store;
    LinuxDesktop m_desktop;
    LinuxCapture m_capture{m_desktop};
    RemoteControl m_remote{m_desktop, m_store};
    Bridge m_bridge{m_desktop, m_capture,
                    // Called from the thread of the connection.
                    [this](Status status) { QMetaObject::invokeMethod(this, [this, status] { OnStatus(status); }); },
                    // Later, also from the window's own thread: a button may still be in use.
                    [this] { QMetaObject::invokeMethod(this, [this] { ClientsChanged(); }, Qt::QueuedConnection); }};
    LinuxUpdates m_updates;
    Updater m_updater{m_bridge, m_store, m_updates,
                      [this] { QMetaObject::invokeMethod(this, [this] { ClientsChanged(); }, Qt::QueuedConnection); }};
    QTimer m_updateTimer;
    bool m_running = false; // Also while the desktop is asking the user.
    int m_run = 0;          // What was reported for an earlier Start does not count.
    bool m_allowed = false; // Since Start.
    int m_retries = 0;
    QElapsedTimer m_working; // Since the desktop takes input.

    QRadioButton* m_hostRole = new QRadioButton(QStringLiteral("Host: the mouse and keyboard are connected here"));
    QRadioButton* m_guestRole = new QRadioButton(QStringLiteral("Client: controlled from the host"));
    QLineEdit* m_code = new QLineEdit;
    QPushButton* m_newCode = new QPushButton(QStringLiteral("Generate new code"));
    QWidget* m_hostFields = new QWidget;
    QLineEdit* m_ip = new QLineEdit;
    QLineEdit* m_name = new QLineEdit;
    QWidget* m_guestFields = new QWidget;
    QLineEdit* m_address = new QLineEdit;
    QPushButton* m_startButton = new QPushButton;
    QLabel* m_status = new QLabel;
    QLabel* m_ping = new QLabel;
    ClientTable* m_clients = nullptr;
    QLabel* m_updateText = new QLabel;
    QPushButton* m_updateButton = new QPushButton;
    QPushButton* m_updateClients = new QPushButton(QString::fromWCharArray(UpdateClientsText));
    QLabel* m_hint = new QLabel;
    QTimer m_pingTimer;
    QMenu m_menu;
    QAction* m_menuStart = nullptr;
    QSystemTrayIcon m_tray;
};

Window::Window()
{
    setWindowTitle(FromWide(TitleText(false)));
    m_bridge.Host().SetList(LoadClients(m_store));
    m_clients = new ClientTable(m_bridge.Host());
    m_code->setMinimumWidth(FieldWidth * 2 / 3);
    m_ip->setReadOnly(true);
    m_name->setReadOnly(true);
    for (QLabel* text : {m_status, m_updateText, m_hint})
    {
        text->setWordWrap(true);
        text->setMinimumWidth(FieldWidth);
    }

    auto* code = new QHBoxLayout;
    code->addWidget(m_code, 1);
    code->addWidget(m_newCode);
    auto* hostFields = new QFormLayout(m_hostFields);
    hostFields->setContentsMargins(0, 0, 0, 0);
    hostFields->addRow(QStringLiteral("Current IP:"), m_ip);
    hostFields->addRow(QStringLiteral("Current ID:"), m_name);
    auto* guestFields = new QVBoxLayout(m_guestFields);
    guestFields->setContentsMargins(0, 0, 0, 0);
    guestFields->addWidget(new QLabel(QStringLiteral("Input host ID or IP:")));
    guestFields->addWidget(m_address);
    auto* settings = new QPushButton(QStringLiteral("Settings..."));
    auto* buttons = new QHBoxLayout;
    buttons->addWidget(m_startButton);
    buttons->addWidget(settings);
    buttons->addStretch();

    auto* updates = new QHBoxLayout;
    updates->addWidget(m_updateButton);
    updates->addWidget(m_updateClients);
    updates->addStretch();

    auto* layout = new QVBoxLayout(this);
    layout->setSizeConstraint(QLayout::SetFixedSize);
    layout->addWidget(m_hostRole);
    layout->addWidget(m_guestRole);
    layout->addSpacing(8);
    layout->addWidget(new QLabel(QStringLiteral("Pairing code (the same on both computers):")));
    layout->addLayout(code);
    layout->addWidget(m_hostFields);
    layout->addWidget(m_guestFields);
    layout->addSpacing(8);
    layout->addLayout(buttons);
    layout->addWidget(m_status);
    layout->addWidget(m_ping);
    layout->addWidget(m_clients);
    layout->addWidget(m_updateText);
    layout->addLayout(updates);
    layout->addWidget(m_hint);

    Settings s = LoadSettings(m_store);
    if (s.isHost && NormalizePairingCode(s.code).empty()) s.code = GeneratePairingCode();
    (s.isHost ? m_hostRole : m_guestRole)->setChecked(true);
    m_code->setText(FromWide(s.code));
    m_address->setText(FromWide(s.address));

    connect(m_hostRole, &QRadioButton::clicked, this, &Window::ChangeRole);
    connect(m_guestRole, &QRadioButton::clicked, this, &Window::ChangeRole);
    connect(m_newCode, &QPushButton::clicked, this, [this] { m_code->setText(FromWide(GeneratePairingCode())); });
    connect(m_startButton, &QPushButton::clicked, this, &Window::Toggle);
    connect(settings, &QPushButton::clicked, this, &Window::EditSettings);
    m_startButton->setDefault(true);
    connect(m_updateButton, &QPushButton::clicked, this, [this] { m_updater.Press(); });
    connect(m_updateClients, &QPushButton::clicked, this, [this] { m_updater.UpdateClients(); });
    connect(&m_updateTimer, &QTimer::timeout, this, [this] { m_updater.Look(); });
    m_updateTimer.start(3600'000);
    ShowUpdate();
    m_updater.Look();

    m_pingTimer.setInterval(1000);
    connect(&m_pingTimer, &QTimer::timeout, this,
            [this]
            {
                if (HostSelected()) m_clients->MeasurePing();
                else m_ping->setText(FromWide(PingText(m_bridge.TakePing())));
            });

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
    ShowStatus(QString::fromWCharArray(StatusText(Status::Stopped)));
}

void Window::Open()
{
    m_ip->setText(LocalIps());
    m_name->setText(ComputerName());
    showNormal();
    raise();
    activateWindow();
}

void Window::closeEvent(QCloseEvent* event)
{
    event->accept();
    if (!m_running) QCoreApplication::quit();
}

void Window::ChangeRole()
{
    const Settings saved = LoadSettings(m_store);
    if (HostSelected())
    {
        if (NormalizePairingCode(m_code->text().toStdWString()).empty()) m_code->setText(FromWide(GeneratePairingCode()));
    }
    // A code created here does not fit the client: it needs the code from the host.
    else m_code->setText(saved.isHost ? QString() : FromWide(saved.code));
    UpdateControls();
}

void Window::UpdateControls()
{
    const bool host = HostSelected();
    for (QWidget* w : std::initializer_list<QWidget*>{m_hostRole, m_guestRole, m_newCode, m_address}) w->setEnabled(!m_running);
    m_code->setEnabled(host || !m_running);
    m_code->setReadOnly(host);
    m_newCode->setVisible(host);
    m_hostFields->setVisible(host);
    m_guestFields->setVisible(!host);
    m_ping->setVisible(!host);
    m_clients->setVisible(host);
    // Wayland does not let a program take the mouse by itself, so here the keys work only in one direction.
    m_hint->setText(
        (host
             ? QStringLiteral("Ctrl+Alt+Home brings the cursor back from a client. From there, Ctrl+Alt+Page Up and Page Down go "
                              "round all computers.")
             : QStringLiteral("Ctrl+Alt+Home on the host switches between the computers."))
        + QStringLiteral("\nClosing the window leaves the program running in the tray. To exit, right-click its icon."));
    m_startButton->setText(QString::fromWCharArray(StartText(host, m_running)));
    m_menuStart->setText(m_startButton->text());
}

void Window::ShowStatus(const QString& text)
{
    m_status->setText(text);
    m_tray.setToolTip(AppName + QStringLiteral(": ") + text);
}

void Window::OnStatus(Status status)
{
    // Reported before Stop, but arrived after it.
    if (!m_running) return;
    m_ping->clear();
    if (status == Status::Connected) m_pingTimer.start();
    else m_pingTimer.stop();
    ShowStatus(QString::fromWCharArray(StatusText(status)));
}

void Window::ClientsChanged()
{
    SaveClients(m_store, m_bridge.Host().List());
    m_updater.TakeNews();
    m_clients->Refresh();
    ShowUpdate();
}

void Window::ShowUpdate()
{
    const UpdateView view = m_updater.View();
    setWindowTitle(FromWide(TitleText(view.test)));
    m_updateText->setVisible(!view.text.empty());
    m_updateText->setText(FromWide(view.text));
    m_updateButton->setVisible(!view.button.empty());
    m_updateButton->setText(FromWide(view.button));
    m_updateButton->setEnabled(view.enabled);
    m_updateClients->setVisible(view.clients);
    m_updateClients->setEnabled(view.clientsEnabled);
}

void Window::Toggle()
{
    if (!m_running) return Start();
    Halt();
    ShowStatus(QString::fromWCharArray(StatusText(Status::Stopped)));
}

void Window::Start()
{
    Settings s = LoadSettings(m_store);
    s.isHost = HostSelected();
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
    ShowStatus(QStringLiteral("Allow InputHop to use the mouse and keyboard: the system is asking."));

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
        ShowStatus(QStringLiteral("The system does not let InputHop use the mouse and keyboard. Press %1 to try again.")
                       .arg(m_startButton->text()));
    };
    if (HostSelected()) return m_capture.Open(onReady, here(giveUp));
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
    ShowStatus(QStringLiteral("The system has stopped taking input from InputHop. Trying again..."));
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
    m_ping->clear();
    UpdateControls();
}

void Window::EditSettings()
{
    Settings s = LoadSettings(m_store);
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("InputHop settings"));
    auto* speed = new QLineEdit(QString::number(s.speedPercent));
    auto* swap = new QCheckBox(QStringLiteral("Swap Ctrl and Win"));
    swap->setChecked(s.swapCtrlAndWin);
    auto* autostart = new QCheckBox(QStringLiteral("Start at login"));
    autostart->setChecked(AutostartEnabled());
    // They matter only on the client.
    speed->setEnabled(!HostSelected());
    swap->setEnabled(!HostSelected());
    auto* updates = new QCheckBox(QString::fromWCharArray(CheckUpdatesText));
    updates->setChecked(s.checkUpdates);
    auto* channel = new QComboBox;
    for (const wchar_t* name : ChannelNames) channel->addItem(QString::fromWCharArray(name));
    channel->setCurrentIndex(s.testChannel);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    auto* form = new QFormLayout(&dialog);
    form->addRow(QStringLiteral("Cursor speed, %:"), speed);
    form->addRow(swap);
    form->addRow(autostart);
    form->addRow(updates);
    form->addRow(QString::fromWCharArray(ChannelText), channel);
    form->addRow(buttons);
    if (dialog.exec() != QDialog::Accepted) return;

    // Read again: Start may have been pressed in the tray menu.
    s = LoadSettings(m_store);
    s.speedPercent = ParseSpeed(speed->text().toStdWString(), s.speedPercent);
    s.swapCtrlAndWin = swap->isChecked();
    s.checkUpdates = updates->isChecked();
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

    Window window;
    bus.registerObject(QStringLiteral("/"), &window, QDBusConnection::ExportScriptableSlots);
    if (QApplication::arguments().contains(QStringLiteral("--tray"))) QTimer::singleShot(0, &window, &Window::Start);
    else window.Open();
    return QApplication::exec();
}

#include "main.moc"
