#include "Installation.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>

namespace
{
QString DataPath(const QString& name)
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + u'/' + name;
}

QString AutostartPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::ConfigLocation) + QStringLiteral("/autostart/") + AppId
         + QStringLiteral(".desktop");
}

// The old file stays until the new one is complete.
bool WriteFile(const QString& path, const QByteArray& data, QFileDevice::Permissions permissions)
{
    QDir().mkpath(QFileInfo(path).path());
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.setPermissions(permissions) && file.write(data) == data.size()
        && file.commit();
}

// With the whole path: the portals do not accept the file if they cannot find the program.
bool WriteDesktopFile(const QString& path, QString exe, const QString& rest)
{
    // In this format a quoted path needs a backslash before these characters, and the file itself needs one more.
    for (const char c : {'\\', '"', '`', '$'}) exe.replace(QLatin1Char(c), QStringLiteral("\\\\") + QLatin1Char(c));
    exe.replace(u'%', QStringLiteral("%%"));
    const QString text = QStringLiteral("[Desktop Entry]\nType=Application\nName=") + AppName + QStringLiteral("\nIcon=") + AppId
                       + QStringLiteral("\nExec=\"") + exe + u'"' + rest + u'\n';
    return WriteFile(path, text.toUtf8(), QFileDevice::ReadOwner | QFileDevice::WriteOwner);
}
}

QString InstalledExe() { return QDir::homePath() + QStringLiteral("/.local/bin/") + AppName; }

bool IsInstalled()
{
    const QFileInfo installed(InstalledExe()), own(QCoreApplication::applicationFilePath());
    return installed.exists() && installed.canonicalFilePath() == own.canonicalFilePath()
        && QFileInfo(installed.path()).isWritable();
}

bool InstallThis()
{
    const QString exe = InstalledExe();
    QFile own(QCoreApplication::applicationFilePath());
    QFile icon(QStringLiteral(":/linux/") + AppId + QStringLiteral(".png"));
    if (!own.open(QIODevice::ReadOnly) || !icon.open(QIODevice::ReadOnly)) return false;
    constexpr auto Private = QFileDevice::ReadOwner | QFileDevice::WriteOwner;
    // The program comes last: if anything fails, the old one is still there.
    return WriteFile(DataPath(QStringLiteral("icons/hicolor/256x256/apps/") + AppId + QStringLiteral(".png")), icon.readAll(),
                     Private)
        && WriteDesktopFile(DataPath(QStringLiteral("applications/") + AppId + QStringLiteral(".desktop")), exe,
                            QStringLiteral("\nComment=One mouse and keyboard for several computers\nCategories=Utility;"))
        && WriteFile(exe, own.readAll(), Private | QFileDevice::ExeOwner);
}

bool AutostartEnabled() { return QFile::exists(AutostartPath()); }

void SetAutostart(bool enable)
{
    if (enable) WriteDesktopFile(AutostartPath(), QCoreApplication::applicationFilePath(), QStringLiteral(" --tray"));
    else QFile::remove(AutostartPath());
}
