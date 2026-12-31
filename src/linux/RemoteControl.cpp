#include "RemoteControl.h"

#include <QString>
#include <utility>

namespace
{
constexpr uint KeyboardAndPointer = 1 | 2;
constexpr uint UntilRevoked = 2;
constexpr const wchar_t* RestoreToken = L"restoreToken";
}

void RemoteControl::Open(std::function<void()> onReady, std::function<void()> onClosed)
{
    Close();
    m_onReady = std::move(onReady);
    m_onClosed = std::move(onClosed);
    m_portal.reset(new PortalSession(QStringLiteral("org.freedesktop.portal.RemoteDesktop"), [this] { Lose(); }));
    m_portal->Create({}, {},
                     [this]
                     {
                         QVariantMap devices{{QStringLiteral("types"), KeyboardAndPointer},
                                             {QStringLiteral("persist_mode"), UntilRevoked}};
                         if (const std::wstring token = m_store.Read(RestoreToken); !token.empty())
                             devices[QStringLiteral("restore_token")] = QString::fromStdWString(token);
                         m_portal->Ask(QStringLiteral("SelectDevices"), {}, devices, {},
                                       [this](const QVariantMap&)
                                       {
                                           m_portal->Ask(QStringLiteral("Start"), {QString()}, {}, {},
                                                         [this](const QVariantMap& results)
                                                         {
                                                             // Every token works only once.
                                                             const QVariant token = results[QStringLiteral("restore_token")];
                                                             m_store.Write(RestoreToken, token.toString().toStdWString());
                                                             Connect();
                                                         });
                                       });
                     });
}

void RemoteControl::Connect()
{
    const int fd = m_portal->ConnectToEis();
    if (fd < 0 || !m_desktop.Connect(fd)) return Lose();
    m_notifier = std::make_unique<QSocketNotifier>(m_desktop.Descriptor(), QSocketNotifier::Read);
    QObject::connect(m_notifier.get(), &QSocketNotifier::activated, m_notifier.get(), [this] { Dispatch(); });
    Dispatch();
}

void RemoteControl::Dispatch()
{
    if (!m_desktop.Dispatch()) return Lose();
    if (!m_desktop.Ready()) return;
    if (const auto onReady = std::exchange(m_onReady, {})) onReady();
}

void RemoteControl::Lose()
{
    const auto onClosed = std::exchange(m_onClosed, {});
    Close();
    if (onClosed) onClosed();
}

void RemoteControl::Close()
{
    m_onReady = m_onClosed = {};
    // May be called from inside the notifier.
    if (m_notifier)
    {
        m_notifier->setEnabled(false);
        m_notifier.release()->deleteLater();
    }
    m_portal.reset();
    m_desktop.Disconnect();
}
