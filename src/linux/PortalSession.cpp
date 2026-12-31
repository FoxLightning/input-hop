#include "PortalSession.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusReply>
#include <QDBusServiceWatcher>
#include <QDBusUnixFileDescriptor>
#include <fcntl.h>
#include <atomic>
#include <utility>

const QString PortalService = QStringLiteral("org.freedesktop.portal.Desktop");
const QString PortalPath = QStringLiteral("/org/freedesktop/portal/desktop");

namespace
{
const QString RequestInterface = QStringLiteral("org.freedesktop.portal.Request");
const QString SessionInterface = QStringLiteral("org.freedesktop.portal.Session");
// The numbers in the answers of all portals.
constexpr uint Success = 0, RefusedByUser = 1, OtherError = 2;

// Names in the paths of requests and sessions must not repeat within the program.
QString NewToken()
{
    static std::atomic<int> last{0};
    return QStringLiteral("inputhop%1").arg(++last);
}

QString PathOf(const QString& kind, const QString& token)
{
    QString sender = QDBusConnection::sessionBus().baseService().mid(1);
    return PortalPath + u'/' + kind + u'/' + sender.replace(u'.', u'_') + u'/' + token;
}

void Send(const QString& path, const QString& interface, const QString& method)
{
    QDBusConnection::sessionBus().send(QDBusMessage::createMethodCall(PortalService, path, interface, method));
}
}

// Waits for the signal with the answer to one question.
class PortalAnswer final : public QObject
{
    Q_OBJECT
public:
    PortalAnswer(QObject* parent, const QString& path, std::function<void(uint, const QVariantMap&)> done)
        : QObject(parent), m_done(std::move(done))
    {
        QDBusConnection::sessionBus().connect(PortalService, path, RequestInterface, QStringLiteral("Response"), this,
                                              SLOT(OnResponse(uint, QVariantMap)));
    }
    void Finish(uint response, const QVariantMap& results)
    {
        deleteLater();
        if (const auto done = std::exchange(m_done, {})) done(response, results);
    }

private slots:
    void OnResponse(uint response, const QVariantMap& results) { Finish(response, results); }

private:
    std::function<void(uint, const QVariantMap&)> m_done;
};

PortalSession::PortalSession(QString interface, std::function<void(PortalEnd)> onClosed)
    : m_interface(std::move(interface)), m_onClosed(std::move(onClosed))
{
    // A portal that has crashed answers nothing and closes nothing. Without this the input could stay caught.
    const auto* watcher =
        new QDBusServiceWatcher(PortalService, QDBusConnection::sessionBus(), QDBusServiceWatcher::WatchForUnregistration, this);
    connect(watcher, &QDBusServiceWatcher::serviceUnregistered, this, [this] { End(PortalEnd::Failure); });
}

void PortalSession::Create(const QVariantList& before, QVariantMap options, std::function<void()> onCreated)
{
    const QString token = NewToken();
    options[QStringLiteral("session_handle_token")] = token;
    // Known in advance, so that no signal is missed.
    const QString path = PathOf(QStringLiteral("session"), token);
    QDBusConnection::sessionBus().connect(PortalService, path, SessionInterface, QStringLiteral("Closed"), this,
                                          SLOT(OnClosed()));
    Request(QStringLiteral("CreateSession"), before, std::move(options), {},
            [this, path, onCreated = std::move(onCreated)](const QVariantMap&)
            {
                m_path = QDBusObjectPath(path);
                onCreated();
            });
}

void PortalSession::Ask(const QString& method, const QVariantList& before, QVariantMap options, const QVariantList& after,
                        Answer onAnswer)
{
    Request(method, QVariantList{QVariant::fromValue(m_path)} + before, std::move(options), after, std::move(onAnswer));
}

void PortalSession::Request(const QString& method, const QVariantList& before, QVariantMap options, const QVariantList& after,
                            Answer onAnswer)
{
    const QString token = NewToken();
    options[QStringLiteral("handle_token")] = token;
    const QString path = PathOf(QStringLiteral("request"), token);
    m_requests.push_back(path);
    auto* answer = new PortalAnswer(this, path,
                                    [this, path, onAnswer = std::move(onAnswer)](uint response, const QVariantMap& results)
                                    {
                                        std::erase(m_requests, path);
                                        if (!m_onClosed) return;
                                        if (response == Success) onAnswer(results);
                                        else End(response == RefusedByUser ? PortalEnd::ByUser : PortalEnd::Failure);
                                    });

    QDBusMessage message = QDBusMessage::createMethodCall(PortalService, PortalPath, m_interface, method);
    message.setArguments(before + QVariantList{options} + after);
    const auto* call = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(message), answer);
    connect(call, &QDBusPendingCallWatcher::finished, answer,
            [answer, method](const QDBusPendingCallWatcher* finished)
            {
                if (!finished->isError()) return;
                qWarning("%s: %s", qPrintable(method), qPrintable(finished->error().message()));
                answer->Finish(OtherError, {});
            });
}

void PortalSession::Tell(const QString& method, const QVariantMap& options)
{
    if (m_path.path().isEmpty()) return;
    QDBusMessage message = QDBusMessage::createMethodCall(PortalService, PortalPath, m_interface, method);
    message << QVariant::fromValue(m_path) << options;
    QDBusConnection::sessionBus().send(message);
}

int PortalSession::ConnectToEis()
{
    QDBusMessage message = QDBusMessage::createMethodCall(PortalService, PortalPath, m_interface, QStringLiteral("ConnectToEIS"));
    message << QVariant::fromValue(m_path) << QVariantMap();
    const QDBusReply<QDBusUnixFileDescriptor> reply = QDBusConnection::sessionBus().call(message);
    // The reply closes its own descriptor.
    return reply.isValid() && reply.value().isValid() ? fcntl(reply.value().fileDescriptor(), F_DUPFD_CLOEXEC, 0) : -1;
}

void PortalSession::OnClosed() { End(PortalEnd::ByUser); }

void PortalSession::End(PortalEnd end)
{
    if (const auto onClosed = std::exchange(m_onClosed, {})) onClosed(end);
}

void PortalSession::Close()
{
    m_onClosed = {};
    for (const QString& request : std::exchange(m_requests, {})) Send(request, RequestInterface, QStringLiteral("Close"));
    if (!m_path.path().isEmpty()) Send(m_path.path(), SessionInterface, QStringLiteral("Close"));
    m_path = {};
}

#include "PortalSession.moc"
