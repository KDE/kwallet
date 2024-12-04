/*
    This file is part of the KDE libraries
    SPDX-FileCopyrightText: 2021 Slava Aseev <nullptrnine@basealt.ru>

    SPDX-License-Identifier: LGPL-2.0-or-later
*/
#include "kwalletfreedesktopsession.h"

#include "botan_helper.h"
#include "ksecretd_debug.h"
#include "kwalletfreedesktopsessionadaptor.h"
#include <QDBusConnection>

#include <botan/block_cipher.h>
#include <botan/cipher_mode.h>
#include <botan/filters.h>
#include <botan/hex.h>
#include <botan/pipe.h>
#include <botan/system_rng.h>

Botan::secure_vector<uint8_t> KWalletFreedesktopSessionAlgorithmDhAes::normalizeUnsignedDhValue(std::span<const uint8_t> value)
{
    // Secret Service uses unsigned 1024-bit DH public keys on the wire. Normalize to exactly 128 bytes to match.
    if (value.size() < FDO_DH_PUBLIC_KEY_SIZE) {
        QByteArray ba = botanToQba(value);
        ba.prepend(FDO_DH_PUBLIC_KEY_SIZE - value.size(), '\0');
        return Botan::secure_vector<uint8_t>(ba.cbegin(), ba.cend());
    }
    if (value.size() > FDO_DH_PUBLIC_KEY_SIZE) {
        // Keep the 128 least-significant bytes.
        QByteArray ba = botanToQba(value);
        ba = ba.last(FDO_DH_PUBLIC_KEY_SIZE);
        return Botan::secure_vector<uint8_t>(ba.cbegin(), ba.cend());
    }
    return Botan::secure_vector<uint8_t>(value.begin(), value.end());
}

QByteArray KWalletFreedesktopSessionAlgorithmDhAes::normalizeUnsignedDhValue(QByteArray value)
{
    // Secret Service uses unsigned 1024-bit DH public keys on the wire. Normalize to exactly 128 bytes to match.
    if (value.size() < FDO_DH_PUBLIC_KEY_SIZE) {
        return value.prepend(FDO_DH_PUBLIC_KEY_SIZE - value.size(), '\0');
    }
    if (value.size() > FDO_DH_PUBLIC_KEY_SIZE) {
        // Keep the 128 least-significant bytes.
        return value.last(FDO_DH_PUBLIC_KEY_SIZE);
    }
    return value;
}

Botan::secure_vector<uint8_t> KWalletFreedesktopSessionAlgorithmDhAes::decodeUnsignedDhValue(const Botan::SymmetricKey &value)
{
    auto normalized = normalizeUnsignedDhValue(botanToQba(value));
    if (!normalized.isEmpty() && (static_cast<unsigned char>(normalized.front()) & 0x80U)) {
        normalized.prepend('\0');
    }
    return Botan::secure_vector<uint8_t>(normalized.cbegin(), normalized.cend());
}

KWalletFreedesktopSession::KWalletFreedesktopSession(KWalletFreedesktopService *service,
                                                     std::unique_ptr<KWalletFreedesktopSessionAlgorithm> algorithm,
                                                     QString sessionPath,
                                                     const QDBusConnection &connection,
                                                     const QDBusMessage &message)
    : m_service(service)
    , m_algorithm(std::move(algorithm))
    , m_sessionPath(std::move(sessionPath))
    , m_serviceBusName(message.service())
{
    (void)new KWalletFreedesktopSessionAdaptor(this);
    QDBusConnection::sessionBus().registerObject(m_sessionPath, this);

    m_serviceWatcher.setConnection(connection);
    m_serviceWatcher.addWatchedService(m_serviceBusName);
    m_serviceWatcher.setWatchMode(QDBusServiceWatcher::WatchForOwnerChange);
    connect(&m_serviceWatcher, &QDBusServiceWatcher::serviceOwnerChanged, this, &KWalletFreedesktopSession::slotServiceOwnerChanged);
}

void KWalletFreedesktopSession::slotServiceOwnerChanged(const QString &, const QString &, const QString &)
{
    fdoService()->deleteSession(m_sessionPath);
}

void KWalletFreedesktopSession::Close()
{
    if (message().service() != m_serviceBusName) {
        sendErrorReply(QDBusError::ErrorType::UnknownObject, QStringLiteral("Can't find session ") + m_sessionPath);
    } else {
        fdoService()->deleteSession(m_sessionPath);
    }
}

QByteArray KWalletFreedesktopSession::negotiationOutput() const
{
    return m_algorithm->negotiationOutput();
}

bool KWalletFreedesktopSession::encrypt(const QDBusMessage &message, FreedesktopSecret &secret) const
{
    if (message.service() != m_serviceBusName) {
        return false;
    }

    return m_algorithm->encrypt(secret);
}

bool KWalletFreedesktopSession::decrypt(const QDBusMessage &message, FreedesktopSecret &secret) const
{
    if (message.service() != m_serviceBusName) {
        return false;
    }

    return m_algorithm->decrypt(secret);
}

KWalletFreedesktopService *KWalletFreedesktopSession::fdoService() const
{
    return m_service;
}

KSecretD *KWalletFreedesktopSession::backend() const
{
    return fdoService()->backend();
}

QDBusObjectPath KWalletFreedesktopSession::fdoObjectPath() const
{
    return QDBusObjectPath(m_sessionPath);
}

QByteArray KWalletFreedesktopSessionAlgorithmPlain::negotiationOutput() const
{
    return QByteArray();
}

bool KWalletFreedesktopSessionAlgorithmPlain::encrypt(FreedesktopSecret &secret) const
{
    secret.parameters = {};
    return true;
}

bool KWalletFreedesktopSessionAlgorithmPlain::decrypt(FreedesktopSecret &) const
{
    return true;
}

KWalletFreedesktopSessionAlgorithmDhAes::KWalletFreedesktopSessionAlgorithmDhAes(const QByteArray &publicKey, const Botan::SymmetricKey &symmetricKey)
    : m_publicKey(publicKey)
    , m_symmetricKey(symmetricKey)
{
}

QByteArray KWalletFreedesktopSessionAlgorithmDhAes::negotiationOutput() const
{
    return normalizeUnsignedDhValue(m_publicKey);
}

bool KWalletFreedesktopSessionAlgorithmDhAes::encrypt(FreedesktopSecret &secret) const
{
    const Botan::InitializationVector iv(Botan::system_rng(), FDO_SECRETS_CIPHER_KEY_SIZE);
    const auto cipher = Botan::get_cipher("AES-128/CBC/PKCS7", m_symmetricKey, iv, Botan::Cipher_Dir::Encryption);

    if (!cipher) {
        qCWarning(KSECRETD_LOG) << "Failed to create cipher for encrypting";
        return false;
    }

    Botan::Pipe pipe(cipher);

    pipe.start_msg();
    pipe.write(secret.value);
    pipe.end_msg();

    secret.value = pipe.read_all();
    secret.parameters = iv.bits_of();

    return true;
}

bool KWalletFreedesktopSessionAlgorithmDhAes::decrypt(FreedesktopSecret &secret) const
{
    const Botan::InitializationVector iv(secret.parameters);
    const auto cipher = Botan::get_cipher("AES-128/CBC/PKCS7", m_symmetricKey, iv, Botan::Cipher_Dir::Decryption);

    if (!cipher) {
        qCWarning(KSECRETD_LOG) << "Failed to create cipher for decrypting";
        return false;
    }

    Botan::Pipe pipe(cipher);

    pipe.process_msg(secret.value);

    secret.value = Botan::secure_vector<uint8_t>(pipe.read_all());

    return true;
}

#include "moc_kwalletfreedesktopsession.cpp"
