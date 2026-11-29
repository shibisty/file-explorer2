#pragma once

#include "connections.h"

class Http;
class QWidget;

// Вход в облака по OAuth 2.0 для настольных программ: открывается браузер,
// ответ принимается на http://127.0.0.1:53682/ (OneDrive — http://localhost:53682/), PKCE.
namespace OAuth {
constexpr int kPort = 53682;
QString redirectUri(const QString &type);

// В потоке интерфейса: интерактивный вход, заполняет токены профиля.
bool authorize(ConnectionProfile &p, QWidget *parent, QString *err);

// В потоке сессии: действующий токен доступа (обновляет по refresh token при необходимости).
// После обновления токены сохраняются через VfsManager::saveProfile.
QString accessToken(Http &http, ConnectionProfile &p, QString *err, bool forceRefresh = false);
} // namespace OAuth
