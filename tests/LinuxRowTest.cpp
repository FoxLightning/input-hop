#include <gtest/gtest.h>

#include <QApplication>
#include <QLineEdit>

#include "ComputerRow.h"

namespace
{
// Needs no screen.
class LinuxRowTest : public testing::Test
{
protected:
    static void SetUpTestSuite()
    {
        qputenv("QT_QPA_PLATFORM", "offscreen");
        static int count = 1;
        static char name[] = "InputHopTests";
        static char* arguments[] = {name, nullptr};
        static const QApplication app(count, arguments);
    }

    // What Ctrl+C copies after a selection of everything.
    static QString Copied(QLineEdit* field)
    {
        field->selectAll();
        return field->selectedText();
    }
    QLineEdit* Field(int index) const { return row.findChildren<QLineEdit*>().at(index); }

    ComputerRow row;
};

// Whoever copies the ID into a client needs all of it.
TEST_F(LinuxRowTest, ALongNameIsCopiedWhole)
{
    const QString name = QStringLiteral("a-computer-with-a-very-long-name-in-the-network.local");
    const QString ips = QStringLiteral("192.168.100.100   192.168.100.101   192.168.100.102");
    row.SetName(name);
    row.SetIp(ips);
    EXPECT_EQ(Copied(Field(0)), name);
    EXPECT_EQ(Copied(Field(1)), ips);
    EXPECT_EQ(Field(0)->toolTip(), name);
}

TEST_F(LinuxRowTest, ALongNameShowsItsBeginning)
{
    row.SetName(QString(200, u'n'));
    EXPECT_EQ(Field(0)->cursorPosition(), 0);
    EXPECT_TRUE(Field(0)->isReadOnly());
}

// The rows are written again every second.
TEST_F(LinuxRowTest, TheSelectionStaysWhileTheTextIsTheSame)
{
    row.SetIp(QStringLiteral("192.168.1.10"));
    Field(1)->setSelection(0, 7);
    row.SetIp(QStringLiteral("192.168.1.10"));
    EXPECT_EQ(Field(1)->selectedText(), QStringLiteral("192.168"));
    row.SetIp(QStringLiteral("192.168.1.11"));
    EXPECT_EQ(Field(1)->text(), QStringLiteral("192.168.1.11"));
}
}
