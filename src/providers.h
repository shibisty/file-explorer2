#pragma once

#include "connections.h"
#include "vfs.h"

// Фабрики провайдеров (реализации — prov_*.cpp)
Provider *createFtpProvider(const ConnectionProfile &p, bool tls);
Provider *createSftpProvider(const ConnectionProfile &p, QString *err);
Provider *createS3Provider(const ConnectionProfile &p);
Provider *createCloudProvider(const ConnectionProfile &p); // dropbox, gdrive, onedrive, box
Provider *createGitProvider(const ConnectionProfile &p);   // github, gitlab, bitbucket

// Начальная папка подключения (домашняя для SFTP)
QString initialPathFor(const ConnectionProfile &p);
