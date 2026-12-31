#include "LinuxCapture.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMetaType>
#include <QPointF>
#include <QSocketNotifier>
#include <QTimer>
#include <chrono>
#include <cmath>
#include <future>
#include <memory>
#include <optional>
#include <utility>

#include "Barriers.h"
#include "CapturedInput.h"
#include "PortalSession.h"
#include "Screen.h"

Q_DECLARE_METATYPE(Barrier)

// Not in the namespace below: Qt would not find them there.
static QDBusArgument& operator<<(QDBusArgument& out, const Barrier& b)
{
    out.beginStructure();
    out << b.x1 << b.y1 << b.x2 << b.y2;
    out.endStructure();
    return out;
}

static const QDBusArgument& operator>>(const QDBusArgument& in, Barrier& b)
{
    in.beginStructure();
    in >> b.x1 >> b.y1 >> b.x2 >> b.y2;
    in.endStructure();
    return in;
}

namespace
{
const QString CaptureInterface = QStringLiteral("org.freedesktop.portal.InputCapture");
constexpr uint KeyboardAndPointer = 1 | 2;
constexpr auto AnswerTimeout = std::chrono::seconds(5);
// A monitor that is being connected causes several changes in a row.
constexpr auto ScreensSettle = std::chrono::milliseconds(200);

std::vector<ScreenRect> ReadZones(const QVariant& zones)
{
    std::vector<ScreenRect> out;
    const auto list = zones.value<QDBusArgument>();
    list.beginArray();
    while (!list.atEnd())
    {
        uint width = 0, height = 0;
        int x = 0, y = 0;
        list.beginStructure();
        list >> width >> height >> x >> y;
        list.endStructure();
        out.push_back({x, y, x + static_cast<int>(width), y + static_cast<int>(height)});
    }
    list.endArray();
    return out;
}
}

// Lives on the thread of the capture. Everything here is called there.
class CaptureWorker final : public QObject
{
    Q_OBJECT
public:
    explicit CaptureWorker(LinuxDesktop& desktop) : m_desktop(desktop) {}

    void Open(std::function<void()> onReady, std::function<void()> onClosed);
    void Close();
    void SetSides(const std::vector<Side>& sides);
    // started: whether the cursor can cross now.
    void Begin(HostInput& host, std::function<void(bool)> started);
    void End();
    void Run(const std::function<void()>& task) const;
    void Release(ScreenPoint p);

private slots:
    void OnActivated(const QDBusObjectPath& session, const QVariantMap& options);
    void OnDeactivated(const QDBusObjectPath& session, const QVariantMap& options);
    void OnDisabled(const QDBusObjectPath& session, const QVariantMap& options);
    void OnZonesChanged(const QDBusObjectPath& session, const QVariantMap& options);

private:
    void Connect();
    void Dispatch();
    void AskZones();
    void PlaceBarriers();
    void PlaceLateBarriers();
    void Lose();
    void ReportStart(bool ok);
    [[nodiscard]] bool IsMine(const QDBusObjectPath& session) const { return m_portal && m_portal->Path() == session; }

    LinuxDesktop& m_desktop;
    std::function<void()> m_onReady, m_onClosed;
    PortalSessionPtr m_portal;
    CapturedInput m_input;
    std::unique_ptr<QSocketNotifier> m_notifier;
    QTimer* m_screensTimer = nullptr;

    std::vector<Side> m_sides;
    bool m_sidesLate = false; // They have changed while the input was here, and the barriers are still the old ones.
    std::vector<ScreenRect> m_screens;
    uint m_zoneSet = 0;
    bool m_screensOld = false; // They have changed, and the new ones are not known yet.
    int m_placing = 0; // The number of the last PlaceBarriers. The answers to the earlier ones do not count.
    HostInput* m_host = nullptr; // Only while connected to a client.
    std::function<void(bool)> m_started;
    bool m_active = false; // The desktop is giving the input to InputHop.
    uint m_activation = 0;
};

void CaptureWorker::Open(std::function<void()> onReady, std::function<void()> onClosed)
{
    if (!m_screensTimer)
    {
        m_screensTimer = new QTimer(this);
        m_screensTimer->setSingleShot(true);
        m_screensTimer->setInterval(ScreensSettle);
        connect(m_screensTimer, &QTimer::timeout, this, &CaptureWorker::AskZones);

        qDBusRegisterMetaType<Barrier>();
        qDBusRegisterMetaType<QList<QVariantMap>>();
        QDBusConnection bus = QDBusConnection::sessionBus();
        const auto listen = [&](const char* signal, const char* slot)
        { bus.connect(PortalService, PortalPath, CaptureInterface, QString::fromLatin1(signal), this, slot); };
        listen("Activated", SLOT(OnActivated(QDBusObjectPath, QVariantMap)));
        listen("Deactivated", SLOT(OnDeactivated(QDBusObjectPath, QVariantMap)));
        listen("Disabled", SLOT(OnDisabled(QDBusObjectPath, QVariantMap)));
        listen("ZonesChanged", SLOT(OnZonesChanged(QDBusObjectPath, QVariantMap)));
    }

    Close();
    m_onReady = std::move(onReady);
    m_onClosed = std::move(onClosed);
    m_portal.reset(new PortalSession(CaptureInterface, [this](PortalEnd) { Lose(); }));
    m_portal->Create({QString()}, {{QStringLiteral("capabilities"), KeyboardAndPointer}}, [this] { Connect(); });
}

void CaptureWorker::Connect()
{
    const int fd = m_portal->ConnectToEis();
    if (fd < 0 || !m_input.Connect(fd)) return Lose();
    m_notifier = std::make_unique<QSocketNotifier>(m_input.Descriptor(), QSocketNotifier::Read);
    connect(m_notifier.get(), &QSocketNotifier::activated, this, &CaptureWorker::Dispatch);
    AskZones();
}

void CaptureWorker::Dispatch()
{
    if (!m_input.Dispatch(m_host)) Lose();
}

void CaptureWorker::AskZones()
{
    if (!m_portal) return;
    m_portal->Ask(QStringLiteral("GetZones"), {}, {}, {},
                  [this](const QVariantMap& results)
                  {
                      m_screens = ReadZones(results[QStringLiteral("zones")]);
                      m_zoneSet = results[QStringLiteral("zone_set")].toUInt();
                      m_screensOld = m_screensTimer->isActive();
                      m_desktop.SetScreens(m_screens);
                      if (const auto onReady = std::exchange(m_onReady, {})) onReady();
                      if (m_host) PlaceBarriers();
                  });
}

// With no client there are no barriers. The portal also has Disable, but in KDE 6.6 it enables instead.
void CaptureWorker::PlaceBarriers()
{
    const int placing = ++m_placing;
    m_sidesLate = false;
    // The portal ends the whole session if the barriers are for the old screens. AskZones comes back here with the new ones.
    if (m_screensOld) return;
    QList<QVariantMap> barriers;
    if (m_host)
        for (const Side side : m_sides)
            for (const Barrier& b : BarriersAt(side, m_screens))
                barriers.append({{QStringLiteral("barrier_id"), static_cast<uint>(barriers.size() + 1)},
                                 {QStringLiteral("position"), QVariant::fromValue(b)}});
    m_portal->Ask(QStringLiteral("SetPointerBarriers"), {}, {}, {QVariant::fromValue(barriers), m_zoneSet},
                  [this, placing, placed = barriers.size()](const QVariantMap& results)
                  {
                      if (!m_host || placing != m_placing) return;
                      const auto failed = qdbus_cast<QList<uint>>(results[QStringLiteral("failed_barriers")]);
                      if (failed.size() < placed) m_portal->Tell(QStringLiteral("Enable"), {});
                      // Without a side there is nothing to place: all clients are Manual.
                      ReportStart(failed.size() < placed || m_sides.empty());
                  });
}

void CaptureWorker::ReportStart(bool ok)
{
    if (const auto started = std::exchange(m_started, {})) started(ok);
}

void CaptureWorker::SetSides(const std::vector<Side>& sides)
{
    if (sides == std::exchange(m_sides, sides) || !m_portal || !m_host) return;
    // New barriers take the input away from InputHop, and the cursor may be on a client that has not changed.
    if (m_active) m_sidesLate = true;
    else PlaceBarriers();
}

void CaptureWorker::PlaceLateBarriers()
{
    if (m_sidesLate && m_portal && m_host) PlaceBarriers();
}

void CaptureWorker::Begin(HostInput& host, std::function<void(bool)> started)
{
    if (!m_portal || m_portal->Path().path().isEmpty()) return started(false);
    m_host = &host;
    m_started = std::move(started);
    PlaceBarriers();
}

void CaptureWorker::End()
{
    ReportStart(false);
    if (!m_host) return;
    m_sidesLate = false;
    m_host->Reset();
    m_host = nullptr;
    if (m_portal) PlaceBarriers();
}

void CaptureWorker::Run(const std::function<void()>& task) const
{
    if (m_host) task();
}

void CaptureWorker::OnActivated(const QDBusObjectPath& session, const QVariantMap& options)
{
    if (!IsMine(session)) return;
    m_active = true;
    m_activation = options[QStringLiteral("activation_id")].toUInt();
    // Where the cursor would be without the edge, so a little outside of the screen.
    const auto at = qdbus_cast<QPointF>(options[QStringLiteral("cursor_position")]);
    const ScreenPoint point{static_cast<int32_t>(std::floor(at.x())), static_cast<int32_t>(std::floor(at.y()))};
    // The desktop may still have an old barrier: then nobody is behind it.
    const std::optional<Side> side = CrossedSide(point, m_sides, m_screens);
    if (!m_host || !side || !m_host->Enter(*side, EdgeRatio(m_desktop, point, *side)))
        Release(ClampTo(point, m_desktop.MonitorRect(point)));
}

// Not sent after an own Release, or sent with the number of an activation that is over.
void CaptureWorker::OnDeactivated(const QDBusObjectPath& session, const QVariantMap& options)
{
    if (!IsMine(session) || !m_active || options[QStringLiteral("activation_id")].toUInt() != m_activation) return;
    // The user has pressed the shortcut of the desktop, Meta+Shift+Esc in KDE.
    m_active = false;
    if (m_host && m_host->Remote()) m_host->Toggle();
    PlaceLateBarriers();
}

// Comes after new barriers and after the shortcut of the desktop. The barriers stay, but they have to be enabled again.
void CaptureWorker::OnDisabled(const QDBusObjectPath& session, const QVariantMap& /*options*/)
{
    if (IsMine(session) && m_host) m_portal->Tell(QStringLiteral("Enable"), {});
}

void CaptureWorker::OnZonesChanged(const QDBusObjectPath& session, const QVariantMap& /*options*/)
{
    if (!IsMine(session)) return;
    m_screensOld = true;
    m_screensTimer->start();
}

void CaptureWorker::Release(ScreenPoint p)
{
    if (!m_portal || !std::exchange(m_active, false)) return;
    m_portal->Tell(QStringLiteral("Release"),
                   {{QStringLiteral("activation_id"), m_activation}, {QStringLiteral("cursor_position"), QPointF(p.x, p.y)}});
    PlaceLateBarriers();
}

void CaptureWorker::Lose()
{
    const auto onClosed = std::exchange(m_onClosed, {});
    Close();
    if (onClosed) onClosed();
}

void CaptureWorker::Close()
{
    End();
    m_onReady = m_onClosed = {};
    if (m_screensTimer) m_screensTimer->stop();
    // May be called from inside the notifier.
    if (m_notifier)
    {
        m_notifier->setEnabled(false);
        m_notifier.release()->deleteLater();
    }
    m_portal.reset();
    m_input = {};
    m_active = false;
    m_screensOld = false;
}

LinuxCapture::LinuxCapture(LinuxDesktop& desktop) : m_worker(new CaptureWorker(desktop))
{
    m_thread.setObjectName(QStringLiteral("Capture"));
    m_worker->moveToThread(&m_thread);
    QObject::connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    m_thread.start();
}

LinuxCapture::~LinuxCapture()
{
    Close();
    m_thread.quit();
    m_thread.wait();
}

void LinuxCapture::Open(std::function<void()> onReady, std::function<void()> onClosed)
{
    QMetaObject::invokeMethod(m_worker, [this, onReady = std::move(onReady), onClosed = std::move(onClosed)]
                              { m_worker->Open(onReady, onClosed); });
}

// Waits, so that afterwards no callback comes.
void LinuxCapture::Close()
{
    QMetaObject::invokeMethod(m_worker, [this] { m_worker->Close(); }, Qt::BlockingQueuedConnection);
}

// At once on the thread of the events, otherwise in turn with Start and Stop.
void LinuxCapture::SetSides(const std::vector<Side>& sides)
{
    QMetaObject::invokeMethod(m_worker, [this, sides] { m_worker->SetSides(sides); });
}

bool LinuxCapture::Start(HostInput& host)
{
    const auto promise = std::make_shared<std::promise<bool>>();
    auto started = promise->get_future();
    QMetaObject::invokeMethod(m_worker,
                              [this, &host, promise] { m_worker->Begin(host, [promise](bool ok) { promise->set_value(ok); }); });
    return started.wait_for(AnswerTimeout) == std::future_status::ready && started.get();
}

// Waits, because host does not live longer than this.
void LinuxCapture::Stop()
{
    QMetaObject::invokeMethod(m_worker, [this] { m_worker->End(); }, Qt::BlockingQueuedConnection);
}

void LinuxCapture::Run(std::function<void()> task)
{
    QMetaObject::invokeMethod(m_worker, [this, task = std::move(task)] { m_worker->Run(task); }, Qt::QueuedConnection);
}

void LinuxCapture::Release(ScreenPoint p) { m_worker->Release(p); }

#include "LinuxCapture.moc"
