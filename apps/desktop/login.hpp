#pragma once

#include <QString>

enum class LoginState
{
    Off,
    On,
    AllUsers,
    Duplicate,
    Repairable,
    Disabled,
    Unavailable
};

bool CreateGameShortcut(const QString& path, const QString& directory, const QString& id);

struct LoginShortcut
{
    QString user;
    QString common;
    QString arguments;

    static LoginShortcut ForProfile(const QString& directory);
    LoginState State() const;
    bool SetEnabled(bool enabled) const;
    bool RemoveDuplicate() const;
};
