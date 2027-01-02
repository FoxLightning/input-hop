#include "LinuxUpdates.h"

#include <QDesktopServices>
#include <QFile>
#include <QFileInfo>
#include <QNetworkReply>
#include <QProcess>
#include <QTemporaryDir>
#include <QUrl>

#include "Installation.h"

// Another copy, for example one that was just built, would not be the one that is replaced.
bool LinuxUpdates::CanInstall() const { return IsInstalled(); }

void LinuxUpdates::Fetch(const std::string& url, std::function<void(std::string)> done)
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

// The new version installs itself. So it has to run on this system before the old one is replaced: a library may be missing.
bool LinuxUpdates::Install(const std::string& package)
{
    // Next to the installed one: a program may start there, in /tmp perhaps not.
    const QTemporaryDir folder(QFileInfo(InstalledExe()).path() + QStringLiteral("/.InputHop-XXXXXX"));
    QFile file(folder.filePath(AppName));
    const auto size = static_cast<qint64>(package.size());
    if (!folder.isValid() || !file.open(QIODevice::WriteOnly) || file.write(package.data(), size) != size || !file.flush()
        || !file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner))
        return false;
    file.close();

    constexpr int PatienceMs = 20'000;
    QProcess installer;
    // Only its errors are of use. If nobody reads the output of this program any more, the message at the end would stop the
    // installer, and a finished update would look like a failure.
    installer.setProcessChannelMode(QProcess::ForwardedErrorChannel);
    installer.setStandardOutputFile(QProcess::nullDevice());
    installer.start(file.fileName(), {QString::fromLatin1(InstallArgument)});
    if (!installer.waitForFinished(PatienceMs) || installer.exitStatus() != QProcess::NormalExit || installer.exitCode() != 0)
        return false;
    m_restart();
    return true;
}

void LinuxUpdates::Open(const std::string& url) { QDesktopServices::openUrl(QUrl(QString::fromStdString(url))); }
