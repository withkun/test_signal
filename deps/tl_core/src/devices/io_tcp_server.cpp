#include <QTcpServer>
#include <QTcpSocket>
#include <QHostAddress>
#include "utils/log.h"
#include "utils/event_holder.h"
#include "devices/io_tcp_server.h"
#include "promise-cpp/add_ons/qt/promise_qt.hpp"
#include <atomic>


class IoTcpServer::Impl {
public:
    Impl(IoTcpServer *thiz,
        const std::string &localAddress,
        int localPort)
        : thiz_(thiz)
        , localAddress_(localAddress)
        , localPort_(localPort)
    {

    }
    void startService();
    void stopService();
    promise::Promise run();
    void runClient(QTcpSocket *tcpSocket);
    void closeClients();

    IoTcpServer *thiz_{ nullptr };
    // 用shared_ptr记录本对象存在，以便其他对象检测本对象的生命周期
    std::shared_ptr<bool> alive_{ std::make_shared<bool>(true) };

    // 监听端口和地址
    std::string localAddress_;
    int localPort_;

    QTcpServer *tcpServer_{ nullptr };

    hi_mutex                                     connMutex_{ LOC };
    hi_condition_variable                        connCond_;
    std::atomic<bool>                            connWaiting_{ false };
    QMap<QString, std::shared_ptr<IoConnection>> clients_;
    promise::Promise runningTask_;
};


promise::Promise IoTcpServer::Impl::run() {


    QTcpServer *tcpServer = new QTcpServer;
    LOG_INFO("==== run stack at at {}", (void *)&tcpServer);
    this->tcpServer_ = tcpServer;
    tcpServer->setMaxPendingConnections(100);

    std::weak_ptr<bool> serverAlive = this->alive_;

    return promise::newPromise(PM_LOC, [=](promise::Defer defer) {

        thiz_->state_ = QTcpServer::tr("try to listen").toStdString();
        bool listened = tcpServer->listen(QHostAddress(QString::fromStdString(localAddress_)), localPort_);
        LOG_INFO("listened = {}", listened);
        if (!listened) {
            thiz_->state_ = QTcpServer::tr("listen failed").toStdString();
            defer.resolve(PM_LOC);
            return;
        }
        else {
            thiz_->state_ = QTcpServer::tr("listen ok").toStdString();
        }

        QTcpServer::connect(tcpServer, &QTcpServer::newConnection, [=]() {
            auto sServerAlive = serverAlive.lock();
            if (sServerAlive) {
                QTcpSocket *tcpSocket = tcpServer->nextPendingConnection();
                runClient(tcpSocket);
            }
        });

    }).finally(PM_LOC, [=] {
        // 关闭服务端
        tcpServer->close();
        tcpServer->deleteLater();
        this->tcpServer_ = nullptr;

        // 关闭所有连接的客户端
        QMap<QString, std::shared_ptr<IoConnection>> backupClients = clients_;
        for (auto &client : backupClients) {
            client->cancel();
            //if (client->tcpSocket_)
            //    client->tcpSocket_->close();
        }

        //thiz_->state_ = QTcpServer::tr("closed").toStdString();
    });

}


void IoTcpServer::Impl::runClient(QTcpSocket *tcpSocket) {

    QString name = QString("%1:%2:%3:%4")
        .arg(tcpSocket->localAddress().toString())
        .arg(tcpSocket->localPort())
        .arg(tcpSocket->peerAddress().toString())
        .arg(tcpSocket->peerPort());

    LOG_INFO("connected {}", name);
    std::shared_ptr<IoConnection> ioTcpPeerConnection = std::make_shared<IoConnection>(tcpSocket);
    std::weak_ptr<IoConnection> wIoConnection = ioTcpPeerConnection;
    std::shared_ptr<bool> pIsFirstPacket = std::make_shared<bool>(true);

    clients_.insert(name, ioTcpPeerConnection);
    thiz_->state_ = QTcpServer::tr("%1 clients connected").arg(clients_.size()).toStdString();

    std::weak_ptr<bool> serverAlive = this->alive_;

    // 错误事件
    std::shared_ptr<bool> inError = std::make_shared<bool>(false);
    QTcpSocket::connect(tcpSocket,
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
        &QTcpSocket::errorOccurred,
#else
        static_cast<void(QAbstractSocket:: *)(QAbstractSocket::SocketError)>(&QAbstractSocket::error),
#endif
        [=](QAbstractSocket::SocketError error) {
        // 防止错误嵌套
        if (inError) return;
        *inError = true;

        auto ioConnection = wIoConnection.lock();
        if (ioConnection) {
            ioConnection->setErrorString(tcpSocket->errorString().toStdString());
        }
        LOG_INFO("errorOccurred {}, {}", name, error);
        tcpSocket->close();
        *inError = false;
    });

    promise::newPromise(PM_LOC, [=](promise::Defer defer) {
        // 断开事件
        QTcpSocket::connect(tcpSocket, &QTcpSocket::disconnected, [=]() {
            LOG_INFO("disconnected {}", name);
            defer.resolve(PM_LOC);
        });

        std::shared_ptr<bool> inAboutToClose = std::make_shared<bool>(false);
        QTcpSocket::connect(tcpSocket, &QTcpSocket::aboutToClose, [=]() {
            // 防止关闭信号嵌套
            if (*inAboutToClose) return;
            *inAboutToClose = true;
            LOG_INFO("deleteLater {}", name);
            defer.resolve(PM_LOC);
            *inAboutToClose = false;
        });
    }).finally(PM_LOC, [=] {
        tcpSocket->close();

        auto ioConnection = wIoConnection.lock();
        if (ioConnection) {
            ioConnection->setQIODevice(nullptr);
        }
        tcpSocket->deleteLater();

        clients_.remove(name);
        thiz_->state_ = QTcpServer::tr("%1 clients connected").arg(clients_.size()).toStdString();
    });
}


void IoTcpServer::Impl::startService() {
    LOG_INFO("startService");
    assertIoThread();
    runningTask_.reject(PM_LOC);
    runningTask_ = promise::doWhile(PM_LOC, [=](promise::DeferLoop loop) {
        this->run().then(PM_LOC, []() {
            return promise::delay(2000);
        }).then(PM_LOC, loop);
    });
}


void IoTcpServer::Impl::stopService() {
    LOG_INFO("stopService");
    assertIoThread();
    runningTask_.reject(PM_LOC);
    runningTask_.clear();

    this->closeClients();
}



IoTcpServer::IoTcpServer(const std::string &localAddress, int localPort)
    : impl_(new Impl(
        this,
        localAddress,
        localPort)) {

}

IoTcpServer::~IoTcpServer() {
}

void IoTcpServer::startService() {
    impl_->startService();
}

void IoTcpServer::stopService() {
    impl_->stopService();
}

std::string IoTcpServer::deviceId() {
    return fmt::format("tcpserver:{}:{}", impl_->localAddress_, impl_->localPort_);
}

void IoTcpServer::Impl::closeClients() {
    // 关闭所有连接的客户端
    QMap<QString, std::shared_ptr<IoConnection>> backupClients = clients_;
    for (auto &client : backupClients) {
        client->close();
    }
}

// 等待连接（在非IO线程调用）
std::vector<std::weak_ptr<IoConnection>> IoTcpServer::waitConnections(int timeoutMs) {
    assertNotIoThread();

    std::vector<std::weak_ptr<IoConnection>> connections;

    auto start = std::chrono::steady_clock::now();
    auto lock = hi_unique_lock(impl_->connMutex_);
    impl_->connWaiting_ = true;
    while (impl_->connWaiting_ && !impl_->clients_.isEmpty()) {

        // 已花费的时间
        auto now = std::chrono::steady_clock::now();
        auto duration = now - start;
        long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(duration).count();
        // 剩余时间
        if (timeoutMs == 0) {
            impl_->connCond_.wait(lock);
        }
        else if (ms < timeoutMs) {
            auto waitMs = timeoutMs - ms;
            impl_->connCond_.wait_for(lock, std::chrono::milliseconds(waitMs));
        }
        else break;
    }
    QMap<QString, std::shared_ptr<IoConnection>> backupClients = impl_->clients_;
    for (auto &client : backupClients) {
        connections.push_back(client);
    }
    impl_->connWaiting_ = false;
    return connections;
}

void IoTcpServer::cancel() {
    std::vector<std::shared_ptr<IoConnection>> connections;
    {
        // 解除等待连接
        auto lock = hi_unique_lock(impl_->connMutex_);
        for (const auto &client : impl_->clients_) {
            connections.push_back(client);
        }
        impl_->connWaiting_ = false;
        impl_->connCond_.notify_all();
    }

    for (auto &connection : connections) {
        // 取消连接
        if (connection)
            connection->cancel();
    }
}
