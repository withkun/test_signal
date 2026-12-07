#include <QSerialPort>
#include "utils/log.h"
#include "devices/io_serial_port.h"
#include "promise-cpp/add_ons/qt/promise_qt.hpp"
#include <atomic>


class IoSerialPort::Impl {
public:
    Impl(IoSerialPort *thiz, const std::shared_ptr<SerialPortDevice> serialPortDevice)
        : thiz_(thiz)
        , serialPortDevice_(serialPortDevice)
        , ioConnection_(nullptr) {
    }
    void startService();
    void stopService();
    promise::Promise run();

    IoSerialPort *thiz_;
    // 用shared_ptr记录本对象存在，以便其他对象检测本对象的生命周期
    std::shared_ptr<bool> alive_{ std::make_shared<bool>() };

    std::shared_ptr<SerialPortDevice> serialPortDevice_;

    hi_mutex                      connMutex_{ LOC };
    hi_condition_variable         connCond_;
    std::atomic<bool>             connWaiting_{ false };
    std::shared_ptr<IoConnection> ioConnection_;
    promise::Promise runningTask_;
};


promise::Promise IoSerialPort::Impl::run() {
    this->ioConnection_.reset();

    // 新建串口
    QSerialPort *serialPort = new QSerialPort;
    std::shared_ptr<bool> pIsFirstPacket = std::make_shared<bool>(true);
    LOG_INFO("==== run stack at at {}", (void *)&serialPort);
    std::shared_ptr<IoConnection> ioConnection = std::make_shared<IoConnection>(serialPort);
    std::weak_ptr<IoConnection> wIoConnection = ioConnection;

    // 设定串口参数
    serialPort->setPortName(QString::fromStdString(serialPortDevice_->devicePath_));

    QSerialPort::BaudRate baudrate = (QSerialPort::BaudRate)serialPortDevice_->baudrate_.getValue();
    serialPort->setBaudRate(baudrate);

    QSerialPort::DataBits dataBits = (QSerialPort::DataBits)serialPortDevice_->dataBits_.getValue();
    serialPort->setDataBits(dataBits);

    QSerialPort::Parity parity = QSerialPort::NoParity;
    if (serialPortDevice_->parity_ == "even") {
        parity = QSerialPort::EvenParity;
    }
    else if (serialPortDevice_->parity_ == "odd") {
        parity = QSerialPort::OddParity;
    }
    else if (serialPortDevice_->parity_ == "none") {
        parity = QSerialPort::NoParity;
    }
    serialPort->setParity(parity);

    QSerialPort::StopBits stopBits = QSerialPort::OneStop;
    if (serialPortDevice_->stopBits_ == "1") {
        stopBits = QSerialPort::OneStop;
    }
    else if (serialPortDevice_->stopBits_ == "1.5") {
        stopBits = QSerialPort::OneAndHalfStop;
    }
    else if (serialPortDevice_->stopBits_ == "2") {
        stopBits = QSerialPort::TwoStop;
    }
    serialPort->setStopBits(stopBits);

    serialPort->setFlowControl(QSerialPort::NoFlowControl);

    std::weak_ptr<bool> alive = this->alive_;

    // 错误事件
    const std::string &deviceId = thiz_->deviceId();
    std::shared_ptr<bool> inError = std::make_shared<bool>(false);
    QSerialPort::connect(serialPort, &QSerialPort::errorOccurred, [=](QSerialPort::SerialPortError error) {
        // 防止错误嵌套
        if (inError) return;
        *inError = true;
        OnScopeExit onScopeExit([&] {
            *inError = false;
        });

        std::string errStr = serialPort->errorString().toStdString();
        auto ioConnection = wIoConnection.lock();
        if (ioConnection) {
            ioConnection->setErrorString(errStr);
        }

        auto sAlive = alive.lock();
        if (sAlive) {
            thiz_->state_ = QSerialPort::tr("serial port error").toStdString();
        }
        LOG_INFO("errorOccurred {}, {}: {}", deviceId, error, errStr);
        serialPort->close();
    });

    return promise::newPromise(PM_LOC, [=](promise::Defer defer) {
        bool isOpen = serialPort->open(QIODevice::ReadWrite);
        LOG_INFO("oepn serial port {} = {}", serialPortDevice_->devicePath_, isOpen);
        if (!isOpen) {
            thiz_->state_ = QSerialPort::tr("open failed").toStdString();
            QSerialPort::SerialPortError err = serialPort->error();
            LOG_ERROR("open serial port {}, err = {}", serialPortDevice_->devicePath_, err);
            defer.resolve(PM_LOC);
            return;
        }
        else {
            thiz_->state_ = QSerialPort::tr("open ok").toStdString();
            {
                auto lock = hi_unique_lock(this->connMutex_);
                this->ioConnection_ = ioConnection;
                this->connCond_.notify_all();
            }
        }

        std::shared_ptr<bool> inAboutToClose = std::make_shared<bool>(false);
        QSerialPort::connect(serialPort, &QSerialPort::aboutToClose, [=]() {
            // 防止关闭信号嵌套
            if (*inAboutToClose) return;
            *inAboutToClose = true;
            LOG_INFO("deleteLater {}", deviceId);
            defer.resolve(PM_LOC);
            *inAboutToClose = false;
        });
    }).finally(PM_LOC, [=] {
        LOG_INFO("finally close");
        serialPort->close();

        {
            auto lock = hi_unique_lock(this->connMutex_);
            if (this->ioConnection_)
                this->ioConnection_->setQIODevice(nullptr);
            this->ioConnection_.reset();
            this->connCond_.notify_all();
        }
        serialPort->deleteLater();
        //thiz_->state_ = QSerialPort::tr("closed").toStdString();
    });
}


void IoSerialPort::Impl::startService() {
    LOG_INFO("startService");
    assertIoThread();
    runningTask_.reject(PM_LOC);
    runningTask_ = promise::doWhile(PM_LOC, [=](promise::DeferLoop loop) {
        this->run().then(PM_LOC, []() {
            return promise::delay(2000);
        }).then(PM_LOC, loop);
    });
}


void IoSerialPort::Impl::stopService() {
    LOG_INFO("stopService");
    assertIoThread();
    runningTask_.reject(PM_LOC);
    runningTask_.clear();
    if (this->ioConnection_)
        this->ioConnection_->cancel();
    PTD;
}

IoSerialPort::IoSerialPort(const std::shared_ptr<SerialPortDevice> serialPortDevice)
    : impl_(new Impl(this, serialPortDevice)) {
}

IoSerialPort::~IoSerialPort() {
}

void IoSerialPort::startService() {
    impl_->startService();
}

void IoSerialPort::stopService() {
    impl_->stopService();
}

std::string IoSerialPort::deviceId() {
    return fmt::format("serial:{}", impl_->serialPortDevice_->devicePath_);
}

// 等待连接（在非IO线程调用）
std::vector<std::weak_ptr<IoConnection>> IoSerialPort::waitConnections(int timeoutMs) {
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
    if (impl_->ioConnection_)
        connections.push_back(impl_->ioConnection_);
    impl_->connWaiting_ = false;
    return connections;
}


void IoSerialPort::cancel() {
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
