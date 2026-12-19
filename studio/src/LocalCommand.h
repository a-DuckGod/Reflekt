// One local connection carries one command. The sender closes its end after writing.
// A readyRead signal may only contain part of a path or JSON document.
#pragma once

#include <QLocalSocket>
#include <QTimer>

#include <memory>

namespace studio {

template<class Receive>
void readLocalCommand(QLocalSocket* socket, qint64 limit, Receive receive) {
    auto bytes = std::make_shared<QByteArray>();
    socket->setReadBufferSize(limit + 1);
    auto drain = [socket, bytes, limit] {
        if (socket->bytesAvailable() && bytes->size() <= limit)
            bytes->append(socket->read(limit + 1 - bytes->size()));
    };
    auto finish = [socket, bytes, limit, drain, receive] {
        drain();
        socket->deleteLater();
        if (bytes->size() <= limit) receive(*bytes);
    };
    if (socket->state() == QLocalSocket::UnconnectedState) return finish();
    QObject::connect(socket, &QLocalSocket::disconnected, socket, finish);
    QObject::connect(socket, &QLocalSocket::readyRead, socket, [socket, bytes, limit, drain] {
        drain();
        if (bytes->size() > limit) socket->abort();
    });
    // Don't hold an incomplete command indefinitely or execute it after a timeout.
    QTimer::singleShot(10000, socket, &QObject::deleteLater);
    drain();
    if (bytes->size() > limit) socket->abort();
}

}  // namespace studio
