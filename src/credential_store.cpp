#include "credential_store.hpp"

#include <QCryptographicHash>
#include <QJsonDocument>

#ifdef Q_OS_WIN
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincred.h>
#endif

namespace twitchstats {
namespace {
#ifdef Q_OS_WIN
QString targetName(const QString &clientId)
{
    const QByteArray hash = QCryptographicHash::hash(clientId.toUtf8(),
                                                    QCryptographicHash::Sha256).toHex();
    return QStringLiteral("OBS.TwitchStats/") + QString::fromLatin1(hash);
}

void setError(QString *error, const QString &text)
{
    if (error)
        *error = text;
}
#endif
} // namespace

bool CredentialStore::available()
{
#ifdef Q_OS_WIN
    return true;
#else
    return false;
#endif
}

QJsonObject CredentialStore::read(const QString &clientId, QString *error)
{
    if (error)
        error->clear();
#ifdef Q_OS_WIN
    if (clientId.isEmpty())
        return {};
    const std::wstring target = targetName(clientId).toStdWString();
    PCREDENTIALW credential = nullptr;
    if (!CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &credential)) {
        if (GetLastError() != ERROR_NOT_FOUND)
            setError(error, QStringLiteral("Windows Credential Manager could not read the saved connection."));
        return {};
    }
    QByteArray bytes(reinterpret_cast<const char *>(credential->CredentialBlob),
                     static_cast<int>(credential->CredentialBlobSize));
    CredFree(credential);
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &parseError);
    bytes.fill('\0');
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        setError(error, QStringLiteral("The saved Twitch connection is invalid. Connect again."));
        return {};
    }
    return document.object();
#else
    Q_UNUSED(clientId)
    return {};
#endif
}

bool CredentialStore::write(const QString &clientId, const QJsonObject &credentials,
                            QString *error)
{
    if (error)
        error->clear();
#ifdef Q_OS_WIN
    if (clientId.isEmpty()) {
        setError(error, QStringLiteral("A Twitch app client ID is required."));
        return false;
    }
    QByteArray bytes = QJsonDocument(credentials).toJson(QJsonDocument::Compact);
    if (bytes.size() > CRED_MAX_CREDENTIAL_BLOB_SIZE) {
        bytes.fill('\0');
        setError(error, QStringLiteral("The Twitch credentials exceed Windows Credential Manager's storage limit."));
        return false;
    }
    const std::wstring target = targetName(clientId).toStdWString();
    const std::wstring username = credentials.value(QStringLiteral("user_id"))
                                     .toString(QStringLiteral("Twitch")).toStdWString();
    CREDENTIALW credential{};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = const_cast<wchar_t *>(target.c_str());
    credential.UserName = const_cast<wchar_t *>(username.c_str());
    credential.CredentialBlobSize = static_cast<DWORD>(bytes.size());
    credential.CredentialBlob = reinterpret_cast<LPBYTE>(bytes.data());
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    const bool saved = CredWriteW(&credential, 0) != FALSE;
    bytes.fill('\0');
    if (!saved)
        setError(error, QStringLiteral("Windows Credential Manager could not save the Twitch connection. It will last only until OBS closes."));
    return saved;
#else
    Q_UNUSED(clientId)
    Q_UNUSED(credentials)
    if (error)
        *error = QStringLiteral("This development build keeps Twitch credentials in memory only.");
    return false;
#endif
}

bool CredentialStore::remove(const QString &clientId, QString *error)
{
    if (error)
        error->clear();
#ifdef Q_OS_WIN
    if (clientId.isEmpty())
        return true;
    const std::wstring target = targetName(clientId).toStdWString();
    if (CredDeleteW(target.c_str(), CRED_TYPE_GENERIC, 0) || GetLastError() == ERROR_NOT_FOUND)
        return true;
    setError(error, QStringLiteral("Windows Credential Manager could not remove the saved Twitch connection."));
    return false;
#else
    Q_UNUSED(clientId)
    return true;
#endif
}

} // namespace twitchstats
