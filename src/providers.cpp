#include "providers.h"

#include "i18n.h"
#include "vfsmanager.h"

Provider *createProvider(const ConnectionProfile &p, QString *error)
{
    if (p.type == u"sftp")
        return createSftpProvider(p, error);
    if (p.type == u"ftp" || p.type == u"ftps")
        return createFtpProvider(p, p.type == u"ftps");
    if (p.type == u"s3")
        return createS3Provider(p);
    if (p.type == u"dropbox" || p.type == u"gdrive" || p.type == u"onedrive" || p.type == u"box")
        return createCloudProvider(p);
    if (p.type == u"github" || p.type == u"gitlab" || p.type == u"bitbucket")
        return createGitProvider(p);
    if (error)
        *error = L("Неизвестный тип подключения: %1").arg(p.type);
    return nullptr;
}

QString initialPathFor(const ConnectionProfile &p)
{
    if ((p.type == u"ftp" || p.type == u"ftps") && !p.remoteDir.isEmpty())
        return p.remoteDir.startsWith(u'/') ? p.remoteDir : u'/' + p.remoteDir;
    return QStringLiteral("/");
}
