#pragma once

#include "application/oauth.hpp"

class QWidget;

bool SignIn(QWidget& parent, atri::oauth::Site site);
