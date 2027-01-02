#pragma once
#include <QObject>
#include <QTimer>
#include <optional>

// Asks the desktop not to fall asleep, for example while files are on their way for an hour and the user works on another computer.
// KDE knows this question, and so do most others. If InputHop crashes, the desktop forgets it by itself.
class Awake final : public QObject
{
public:
    Awake();
    // Can be called again and again. After false it stays awake for some minutes: the connection may only have broken.
    void Set(bool on);

private:
    void Ask();
    static void Release(uint cookie);

    bool m_on = false;
    QTimer m_end;
    std::optional<uint> m_cookie; // The answer: with it the question is taken back.
};
