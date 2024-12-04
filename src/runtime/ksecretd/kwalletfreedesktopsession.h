/*
    This file is part of the KDE libraries
    SPDX-FileCopyrightText: 2021 Slava Aseev <nullptrnine@basealt.ru>

    SPDX-License-Identifier: LGPL-2.0-or-later
*/
#ifndef _KWALLETFREEDESKTOPSESSION_H_
#define _KWALLETFREEDESKTOPSESSION_H_

#include "kwalletfreedesktopservice.h"
#include <QDBusContext>
#include <QDBusObjectPath>
#include <QDBusServiceWatcher>

#include <botan/symkey.h>

#define FDO_SECRETS_SESSION_PATH FDO_SECRETS_SERVICE_OBJECT "/session/"

class KSecretD;

class KWalletFreedesktopSessionAlgorithm
{
public:
    virtual ~KWalletFreedesktopSessionAlgorithm() = default;
    virtual QByteArray negotiationOutput() const = 0;
    virtual bool encrypt(FreedesktopSecret &secret) const = 0;
    virtual bool decrypt(FreedesktopSecret &secret) const = 0;
};

class KWalletFreedesktopSession : public QObject, protected QDBusContext
{
    Q_OBJECT

public:
    KWalletFreedesktopSession(class KWalletFreedesktopService *parent,
                              std::unique_ptr<KWalletFreedesktopSessionAlgorithm> algorithm,
                              QString sessionPath,
                              const QDBusConnection &connection,
                              const QDBusMessage &message);

    KWalletFreedesktopService *fdoService() const;

    KSecretD *backend() const;
    QDBusObjectPath fdoObjectPath() const;

    QByteArray negotiationOutput() const;
    bool encrypt(const QDBusMessage &message, FreedesktopSecret &secret) const;
    bool decrypt(const QDBusMessage &message, FreedesktopSecret &secret) const;

private Q_SLOTS:
    void slotServiceOwnerChanged(const QString &name, const QString &oldOwner, const QString &newOwner);

private:
    class KWalletFreedesktopService *m_service;
    std::unique_ptr<KWalletFreedesktopSessionAlgorithm> m_algorithm;
    QString m_sessionPath;
    QString m_serviceBusName;
    QDBusServiceWatcher m_serviceWatcher;

    /* Freedesktop API */

    /* org.freedesktop.Secret.Session methods */
public Q_SLOTS:
    void Close();
};

class KWalletFreedesktopSessionAlgorithmPlain : public KWalletFreedesktopSessionAlgorithm
{
public:
    QByteArray negotiationOutput() const override;
    bool encrypt(FreedesktopSecret &secret) const override;
    bool decrypt(FreedesktopSecret &secret) const override;
};

class KWalletFreedesktopSessionAlgorithmDhAes : public KWalletFreedesktopSessionAlgorithm
{
public:
    KWalletFreedesktopSessionAlgorithmDhAes(const QByteArray &publicKey, const Botan::SymmetricKey &symmetricKey);

    static Botan::secure_vector<uint8_t> normalizeUnsignedDhValue(std::span<const uint8_t> value);
    static QByteArray normalizeUnsignedDhValue(QByteArray value);
    static Botan::secure_vector<uint8_t> decodeUnsignedDhValue(const Botan::SymmetricKey &value);

    QByteArray negotiationOutput() const override;
    bool encrypt(FreedesktopSecret &secret) const override;
    bool decrypt(FreedesktopSecret &secret) const override;

private:
    QByteArray m_publicKey;
    Botan::SymmetricKey m_symmetricKey;
};

#endif
