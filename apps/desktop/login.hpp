#pragma once

#include <QString>

enum class LoginState
{
    Off,
    On,
    AllUsers,
    Unavailable
};

struct LoginShortcut
{
    QString user;
    QString common;
    QString arguments;

    static LoginShortcut ForProfile(const QString& directory);
    LoginState State() const;
    bool SetEnabled(bool enabled) const;
};
