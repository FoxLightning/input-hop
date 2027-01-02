#include "Awake.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <utility>

#include "Transfer.h"

namespace
{
QDBusMessage Call(const char* method)
{
    return QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.PowerManagement"), QStringLiteral("/org/freedesktop/PowerManagement/Inhibit"),
        QStringLiteral("org.freedesktop.PowerManagement.Inhibit"), QString::fromLatin1(method));
}
}

Awake::Awake()
{
    m_end.setSingleShot(true);
    m_end.setInterval(AwakeTime);
    connect(&m_end, &QTimer::timeout, this,
            [this]
            {
                m_on = false;
                if (m_cookie) Release(*std::exchange(m_cookie, std::nullopt));
            });
}

void Awake::Set(bool on)
{
    if (!on)
    {
        if (m_on && !m_end.isActive()) m_end.start();
        return;
    }
    m_end.stop();
    if (!std::exchange(m_on, true)) Ask();
}

void Awake::Ask()
{
    auto* const answer = new QDBusPendingCallWatcher(
        QDBusConnection::sessionBus().asyncCall(Call("Inhibit") << QStringLiteral("InputHop")
                                                                << QStringLiteral("Copying to another computer")),
        this);
    connect(answer, &QDBusPendingCallWatcher::finished, this,
            [this, answer]
            {
                answer->deleteLater();
                const QDBusPendingReply<uint> cookie = *answer;
                // This desktop does not know the question.
                if (cookie.isError()) return;
                // It may be over already, or the next one has begun and has asked too.
                if (m_on && !m_cookie) m_cookie = cookie.value();
                else Release(cookie.value());
            });
}

void Awake::Release(uint cookie) { QDBusConnection::sessionBus().asyncCall(Call("UnInhibit") << cookie); }
