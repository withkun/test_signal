#include <QTcpServer>
#include <QTcpSocket>
#include "utils/thread_pool.h"
#include "utils/log.h"
#include "utils/qt_utils.h"
#include "utils/event_holder.h"
#include "devices/io_tcp_client.h"
#include "promise-cpp/add_ons/qt/promise_qt.hpp"
#include <atomic>
#include <chrono>
#ifdef _WIN32
#include <winsock2.h>
#endif



#define CONNECT_TIMEOUT_MIN_MS 10000
#define CONNECT_TIMEOUT_MAX_MS 20000
#define CONNECT_TIMEOUT_STEP_MS 500

bool setLinger(SOCKET fd) {
    // 读取 SO_LINGER 选项
    linger ling;
    int optlen = sizeof(ling);
    if (getsockopt(fd, SOL_SOCKET, SO_LINGER, (char *)&ling, &optlen) == -1) {
        LOG_ERROR("Error getsockopt SO_LINGER for fd = {}", fd);
        return false;
    }

    LOG_INFO("getsockopt: ling.l_onoff = {}, ling.l_linger = {}", ling.l_onoff, ling.l_linger);

    ling.l_onoff = 1;  // 启用 SO_LINGER
    ling.l_linger = 0; // 设置 linger 时间为 0 秒

    if (setsockopt(fd, SOL_SOCKET, SO_LINGER, (char const *)&ling, sizeof(ling)) == -1) {
        LOG_ERROR("Error setsockopt SO_LINGER for fd = {}", fd);
        return false;
    }

    LOG_INFO("setsockopt: ling.l_onoff = {}, ling.l_linger = {}", ling.l_onoff, ling.l_linger);
    return true;
}


class IoTcpClient::Impl {
public:
    Impl(IoTcpClient *thiz,
        const std::string &deviceName,
        const std::string &peerAddress,
        int peerPort)
        : thiz_(thiz)
        , deviceName_(deviceName)
        , peerAddress_(peerAddress)
        , peerPort_(peerPort)
        , connectRetryMs_(CONNECT_TIMEOUT_MIN_MS)
    {

    }
    void startService();
    void stopService();
    promise::Promise run();

    IoTcpClient *thiz_;

    // 用shared_ptr记录本对象存在，以便其他对象检测本对象的生命周期
    std::shared_ptr<bool> alive_{ std::make_shared<bool>() };

    // 连接端口和地址
    std::string deviceName_;
    std::string peerAddress_;
    int peerPort_;

    hi_mutex                      connMutex_{ LOC };
    hi_condition_variable         connCond_;
    std::atomic<bool>             connWaiting_{ false };
    std::shared_ptr<IoConnection> ioConnection_;

    promise::Promise runningTask_;

    // 连接超时控制
    QExTimerHandler connectTimer_;
    int connectRetryMs_;
};

promise::Promise IoTcpClient::Impl::run() {
    {
        auto lock = hi_unique_lock(this->connMutex_);
        this->ioConnection_.reset();
        this->connCond_.notify_all();
    }

    QTcpSocket *tcpSocket = new QTcpSocket;
    std::shared_ptr<bool> pIsFirstPacket = std::make_shared<bool>(true);
    LOG_INFO("==== run stack at at {}", (void *)&tcpSocket);
    std::shared_ptr<IoConnection> ioConnection = std::make_shared<IoConnection>(tcpSocket);
    std::weak_ptr<IoConnection> wIoConnection = ioConnection;
    const std::string &deviceId = thiz_->deviceId();

    std::weak_ptr<bool> alive = this->alive_;

    // 错误事件
    std::shared_ptr<bool> inError = std::make_shared<bool>(false);
    QTcpSocket::connect(tcpSocket,
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
        & QTcpSocket::errorOccurred,
#else
        static_cast<void(QAbstractSocket:: *)(QAbstractSocket::SocketError)>(&QAbstractSocket::error),
#endif
        [=](QAbstractSocket::SocketError error) {
        // 防止错误嵌套
        if (inError) return;
        *inError = true;
        OnScopeExit onScopeExit([&] {
            *inError = false;
        });

        LOG_INFO("errorOccurred {}, {}", deviceId, error);

        std::string errStr = tcpSocket->errorString().toStdString();
        auto ioConnection = wIoConnection.lock();
        if (ioConnection) {
            ioConnection->setErrorString(errStr);
        }

        auto sAlive = alive.lock();
        if (sAlive) {
            thiz_->state_ = QTcpSocket::tr("connect error").toStdString();
        }
        tcpSocket->close();
        LOG_INFO("errorOccurred {}, {}: {}", deviceId, error, errStr);
    });

    return promise::newPromise(PM_LOC, [=](promise::Defer defer) {
        // 连接事件
        QTcpSocket::connect(tcpSocket, &QTcpSocket::connected, [=]() {

            qintptr fd = tcpSocket->socketDescriptor();
            LOG_INFO("raw fd = {}", fd);
            if (fd >= 0)
                setLinger(fd);

            auto sAlive = alive.lock();
            if (sAlive) {
                thiz_->state_ = QTcpSocket::tr("connect ok").toStdString();
            }
            LOG_INFO("connected {}", deviceId);
            defer.resolve(PM_LOC);
        });

        // 连接端口和地址
        thiz_->state_ = QTcpSocket::tr("try to connect").toStdString();
        tcpSocket->connectToHost(QString::fromStdString(peerAddress_), peerPort_);
        //bool connected = tcpSocket_->waitForConnected();
        //if (!connected) {
        //    return;
        //}

        this->connectTimer_ = qSetTimeout(LOC, [=](const ::Loc &) {
            //LOG_INFO("timeout");
            auto ioConnection = wIoConnection.lock();
            if (ioConnection) {
                ioConnection->setErrorString(QTcpSocket::tr("connect timeout").toStdString());
            }
            LOG_INFO("this->connectRetryMs_ = {}", this->connectRetryMs_);
            defer.reject(PM_LOC, QAbstractSocket::SocketTimeoutError);
        }, this->connectRetryMs_);

        if (this->connectRetryMs_ < CONNECT_TIMEOUT_MAX_MS)
            this->connectRetryMs_ += CONNECT_TIMEOUT_STEP_MS;

    }).then(PM_LOC, [=]() {
        // 连接成功
        qClearTimeout(this->connectTimer_);
        {
            auto lock = hi_unique_lock(this->connMutex_);
            this->ioConnection_ = ioConnection;
            this->connCond_.notify_all();
        }
        this->connectRetryMs_ = CONNECT_TIMEOUT_MIN_MS;

        return promise::newPromise(PM_LOC, [=](promise::Defer defer) {
            // 断开事件
            QTcpSocket::connect(tcpSocket, &QTcpSocket::disconnected, [=]() {
                auto sAlive = alive.lock();
                if (sAlive) {
                    thiz_->state_ = QTcpSocket::tr("disconnected").toStdString();
                }
                LOG_INFO("disconnected {}", deviceId);
                tcpSocket->close();
                LOG_INFO("disconnected {}", deviceId);
                defer.resolve(PM_LOC);
            });

            std::shared_ptr<bool> inAboutToClose = std::make_shared<bool>(false);
            QTcpSocket::connect(tcpSocket, &QTcpSocket::aboutToClose, [=]() {
                // 防止关闭信号嵌套
                if (*inAboutToClose) return;
                *inAboutToClose = true;
                LOG_INFO("deleteLater {}", deviceId);
                defer.resolve(PM_LOC);
                *inAboutToClose = false;
            });
        });
    }, [=](QAbstractSocket::SocketError error) {
        qClearTimeout(this->connectTimer_);
        LOG_INFO("SocketError = {}", error);
    }).finally(PM_LOC, [=] {
        LOG_INFO("finally close");
        tcpSocket->close();

        {
            auto lock = hi_unique_lock(this->connMutex_);
            if (this->ioConnection_) {
                this->ioConnection_->setQIODevice(nullptr);
            }
            this->ioConnection_.reset();
            this->connCond_.notify_all();
        }

        tcpSocket->deleteLater();
        //thiz_->state_ = QTcpSocket::tr("closed").toStdString();
    });
}


void IoTcpClient::Impl::startService() {
    LOG_INFO("startService");
    assertIoThread();
    runningTask_.reject(PM_LOC);
    runningTask_ = promise::doWhile(PM_LOC, [=](promise::DeferLoop loop) {
        this->run().then(PM_LOC, []() {
            return promise::delay(2000);
        }).then(PM_LOC, loop);
    }).then(PM_LOC, [] {
        PTI;
    }, [] {
        PTI;
    });
}


void IoTcpClient::Impl::stopService() {
    LOG_INFO("stopService");
    assertIoThread();
    runningTask_.reject(PM_LOC);
    runningTask_.clear();
    if (this->ioConnection_)
        this->ioConnection_->cancel();
    PTI;
}


IoTcpClient::IoTcpClient(const std::string &deviceName, const std::string &peerAddress, int peerPort)
    : impl_(new Impl(
        this,
        deviceName,
        peerAddress,
        peerPort)
    ) {

}

IoTcpClient::~IoTcpClient() {
}

void IoTcpClient::startService() {
    impl_->startService();

}

void IoTcpClient::stopService() {
    impl_->stopService();
}


std::string IoTcpClient::deviceId() {
    return fmt::format("tcpclient:{}:{}:{}", impl_->deviceName_, impl_->peerAddress_, impl_->peerPort_);
}

// 等待连接（在非IO线程调用）
std::vector<std::weak_ptr<IoConnection>> IoTcpClient::waitConnections(int timeoutMs) {
    assertNotIoThread();

    std::vector<std::weak_ptr<IoConnection>> connections;

    auto start = std::chrono::steady_clock::now();
    auto lock = hi_unique_lock(impl_->connMutex_);
    impl_->connWaiting_ = true;
    while (impl_->connWaiting_ && !impl_->ioConnection_) {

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
    if(impl_->ioConnection_)
        connections.push_back(impl_->ioConnection_);
    impl_->connWaiting_ = false;
    return connections;
}

void IoTcpClient::cancel() {
    std::shared_ptr<IoConnection> connection;
    {
        // 解除等待连接
        auto lock = hi_unique_lock(impl_->connMutex_);
        connection = impl_->ioConnection_;
        impl_->connWaiting_ = false;
        impl_->connCond_.notify_all();
    }

    // 取消连接
    if (connection)
        connection->cancel();
}

