#pragma once
#include <QDBusObjectPath>
#include <QObject>
#include <QVariantMap>
#include <functional>
#include <memory>
#include <vector>

// Why there is no session any more.
enum class PortalEnd {
    ByUser, // They refused it, or stopped it in the desktop.
    Failure // Something in the desktop does not work, maybe only for a moment.
};

// Something that the user allows to a program: the desktop asks them, and from then on the session is open.
// See https://flatpak.github.io/xdg-desktop-portal/docs/
class PortalSession final : public QObject
{
    Q_OBJECT
public:
    using Answer = std::function<void(const QVariantMap& results)>;

    // onClosed: there is no session, or it has ended. Then nothing more comes from it.
    PortalSession(QString interface, std::function<void(PortalEnd)> onClosed);

    // CreateSession. Some portals want other arguments before the options.
    void Create(const QVariantList& before, QVariantMap options, std::function<void()> onCreated);
    // A question that is answered later, maybe by the user. A refusal closes the session, unless there is onRefused.
    void Ask(const QString& method, const QVariantList& before, QVariantMap options, const QVariantList& after, Answer onAnswer,
             std::function<void()> onRefused = {});
    // A message without an answer.
    void Tell(const QString& method, const QVariantMap& options);
    // The connection for libei, or -1.
    [[nodiscard]] int ConnectToEis();
    [[nodiscard]] const QDBusObjectPath& Path() const { return m_path; }
    // Also takes back the question that the user sees at this moment. onClosed is not called.
    void Close();

private slots:
    void OnClosed();

private:
    void End(PortalEnd end);
    void Request(const QString& method, const QVariantList& before, QVariantMap options, const QVariantList& after,
                 Answer onAnswer, std::function<void()> onRefused);

    const QString m_interface;
    std::function<void(PortalEnd)> m_onClosed; // Empty after the end.
    QDBusObjectPath m_path;
    std::vector<QString> m_requests; // Not answered yet.
};

// The session is often closed from inside its own answer, so it must live a little longer.
struct CloseSession
{
    void operator()(PortalSession* session) const
    {
        session->Close();
        session->deleteLater();
    }
};
using PortalSessionPtr = std::unique_ptr<PortalSession, CloseSession>;

// Where the signals of all portals come from.
extern const QString PortalService, PortalPath;
