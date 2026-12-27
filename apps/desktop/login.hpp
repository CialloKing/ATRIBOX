#pragma once

#include "application/worker.hpp"

#include <QString>

enum class LoginTarget
{
    Desktop,
    Monitor
};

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
bool StartsAtLogin(LoginState state);

struct LoginShortcut
{
    QString user;
    QString common;
    QString arguments;

    static LoginShortcut ForProfile(const QString& directory, LoginTarget target = LoginTarget::Desktop);
    LoginState State() const;
    bool SetEnabled(bool enabled) const;
    bool RemoveDuplicate() const;
};

atri::Result<atri::WorkerStatus> ChangeMonitoring(const std::filesystem::path& file,
                                                  const LoginShortcut& shortcut, atri::WorkerAction action);
