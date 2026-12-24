#pragma once

#include "application/oauth.hpp"

class QWidget;
class QString;

bool SignIn(QWidget& parent, atri::oauth::Site site, const QString& client);
