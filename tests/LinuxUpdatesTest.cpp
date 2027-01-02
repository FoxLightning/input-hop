#include "LinuxUpdates.h"

#include <gtest/gtest.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <unistd.h>
#include <cstdio>

#include "Installation.h"
#include "QtProgram.h"

namespace
{
QByteArray Content(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// With a home folder of its own. A space and a $ in its name: the .desktop file has to quote them.
class LinuxUpdatesTest : public testing::Test
{
protected:
    void SetUp() override
    {
        StartQt();
        ASSERT_TRUE(folder.isValid());
        ASSERT_TRUE(QDir().mkpath(home));
        qputenv("HOME", home.toUtf8());
        for (const char* name : {"XDG_DATA_HOME", "XDG_CONFIG_HOME"}) qunsetenv(name);
    }
    // As the user does it with the downloaded file.
    static bool InstallProgram()
    {
        return QProcess::execute(QStringLiteral(INPUTHOP_PROGRAM), {QString::fromLatin1(InstallArgument)}) == 0;
    }
    bool Install(const QByteArray& package) { return updates.Install(package.toStdString()); }

    const QTemporaryDir folder;
    const QString home = folder.filePath(QStringLiteral("a $home"));
    const QString exe = home + QStringLiteral("/.local/bin/InputHop");
    const QString autostart = home + QStringLiteral("/.config/autostart/io.github.foxlightning.inputhop.desktop");
    int restarts = 0;
    LinuxUpdates updates{[this] { ++restarts; }};
};

TEST_F(LinuxUpdatesTest, TheProgramInstallsItselfForThisUser)
{
    ASSERT_TRUE(InstallProgram());
    EXPECT_EQ(Content(exe), Content(QStringLiteral(INPUTHOP_PROGRAM)));
    EXPECT_TRUE(QFileInfo(exe).isExecutable());
    const QByteArray menu = Content(home + QStringLiteral("/.local/share/applications/io.github.foxlightning.inputhop.desktop"));
    const QByteArray quoted = home.toUtf8().replace("$", "\\\\$");
    EXPECT_TRUE(menu.contains("\nExec=\"" + quoted + "/.local/bin/InputHop\"\n")) << menu.constData();
    const QString icons = home + QStringLiteral("/.local/share/icons/hicolor/256x256/apps/");
    EXPECT_FALSE(Content(icons + QStringLiteral("io.github.foxlightning.inputhop.png")).isEmpty());
    EXPECT_FALSE(AutostartEnabled()) << "nobody has asked for it";
}

TEST_F(LinuxUpdatesTest, InstallingLeavesTheStartAtLoginAlone)
{
    SetAutostart(true);
    QFile file(autostart);
    ASSERT_TRUE(file.open(QIODevice::Append) && file.write("Hidden=true\n") > 0);
    file.close();
    const QByteArray before = Content(autostart);
    ASSERT_TRUE(before.contains("InputHopTests\" --tray\n"));
    ASSERT_TRUE(InstallProgram());
    EXPECT_EQ(Content(autostart), before);
    SetAutostart(false);
    EXPECT_FALSE(AutostartEnabled());
}

TEST_F(LinuxUpdatesTest, OnlyTheInstalledOneReplacesItself)
{
    EXPECT_FALSE(updates.CanInstall());
    ASSERT_TRUE(InstallProgram());
    EXPECT_FALSE(updates.CanInstall()) << "this is another copy";
    ASSERT_TRUE(QFile::remove(exe));
    ASSERT_TRUE(QFile::link(QCoreApplication::applicationFilePath(), exe));
    EXPECT_TRUE(updates.CanInstall());
}

TEST_F(LinuxUpdatesTest, AnUpdateReplacesTheProgram)
{
    ASSERT_TRUE(InstallProgram());
    const QByteArray program = Content(exe);
    QFile old(exe);
    ASSERT_TRUE(old.open(QIODevice::WriteOnly) && old.write("the old version") > 0);
    old.close();
    EXPECT_TRUE(Install(program));
    EXPECT_EQ(Content(exe), program);
    EXPECT_EQ(restarts, 1);
    EXPECT_EQ(QDir(QFileInfo(exe).path()).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot).size(), 1)
        << "nothing else is left there";
}

// As when InputHop was started by a program that has read its output and has ended.
TEST_F(LinuxUpdatesTest, AnUpdateWorksWhenNobodyReadsTheOutput)
{
    ASSERT_TRUE(InstallProgram());
    const QByteArray program = Content(exe);
    int ends[2]{};
    ASSERT_EQ(pipe(ends), 0);
    close(ends[0]);
    fflush(stdout);
    const int before = dup(STDOUT_FILENO);
    dup2(ends[1], STDOUT_FILENO);
    const bool installed = Install(program);
    dup2(before, STDOUT_FILENO);
    close(before);
    close(ends[1]);
    EXPECT_TRUE(installed);
    EXPECT_EQ(restarts, 1);
}

// It would be too late to notice that after the old one is gone.
TEST_F(LinuxUpdatesTest, AVersionThatDoesNotRunHereIsNotInstalled)
{
    ASSERT_TRUE(InstallProgram());
    const QByteArray program = Content(exe);
    for (const char* package : {"", "not a program", "#!/bin/sh\nexit 1\n", "#!/bin/sh\nkill -9 $$\n"})
        EXPECT_FALSE(Install(package)) << package;
    EXPECT_EQ(Content(exe), program);
    EXPECT_EQ(restarts, 0);
}
}
