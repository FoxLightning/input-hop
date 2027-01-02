#pragma once
#include <QApplication>

// Qt allows only one of them for all tests. Needs no screen.
inline void StartQt()
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    static int count = 1;
    static char name[] = "InputHopTests";
    static char* arguments[] = {name, nullptr};
    static const QApplication app(count, arguments);
}
