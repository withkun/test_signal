#include <QTcpServer>
#include <QTcpSocket>
#include "utils/log.h"
#include "devices/io_service.h"
#include "devices/io_tcp_client.h"
#include "devices/io_tcp_server.h"
#include "devices/io_serial_port.h"
#include "promise-cpp/add_ons/qt/promise_qt.hpp"
#include <atomic>


class IoConnection::Impl {
public:
    QIODevice *qioDevice_{ nullptr };
    hi_mutex   ownerMutex_{ LOC };

    // 读buffer管理
    std::vector<char>       readBuffer_;
    size_t                  writeLen_{ 0 };
    hi_mutex                ioMutex_{ LOC };
    hi_condition_variable   ioCond_;

    std::string             errorString_;
    std::atomic<bool>       isFinished_{ false };
    EventHolder             eventHolder_;
    std::vector<char>       tempReaderBuffer_;

    void init();
    void unInit();
};


IoConnection::IoConnection(QIODevice *qioDevice)
    : impl_(new Impl) {
    impl_->qioDevice_ = qioDevice;
    impl_->writeLen_ = 0;
    impl_->readBuffer_.reserve(1024);
    impl_->tempReaderBuffer_.resize(1024);

    assertIoThread();
    impl_->init();
}

IoConnection::~IoConnection() {
    //assertIoThread();
    TlApplication::runInIoThread([this] {
        impl_->unInit();
    }, true);
}

// 获取qt设备指针
QIODevice *IoConnection::getQIODevice() {
    return impl_->qioDevice_;
}

void IoConnection::setQIODevice(QIODevice *qioDevice) {
    impl_->qioDevice_ = qioDevice;
}

// 清除缓存
void IoConnection::clearCache() {
    auto lock = hi_unique_lock(impl_->ioMutex_);
    impl_->readBuffer_.clear();
    impl_->ioCond_.notify_all();
}

// 读数据
ResultEx<int> IoConnection::read(char *buf, int size, int timeoutMs) {
    assertNotIoThread();

    int ok = 0;
    {
        auto lock = hi_unique_lock(impl_->ioMutex_);
        auto start = std::chrono::steady_clock::now();
        while (ok < size) {
            if (impl_->isFinished_) break;
            int toRead = size - ok;
            if (toRead > (int)impl_->readBuffer_.size())
                toRead = (int)impl_->readBuffer_.size();
            memcpy(buf + ok, impl_->readBuffer_.data(), (size_t)toRead);
            impl_->readBuffer_.erase(impl_->readBuffer_.begin(), impl_->readBuffer_.begin() + toRead);

            ok += toRead;

            if (ok >= size) break;

            // 已花费的时间
            auto now = std::chrono::steady_clock::now();
            auto duration = now - start;
            long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(duration).count();
            // 剩余时间
            if (timeoutMs == 0) {
                impl_->ioCond_.wait(lock);
            }
            else if (ms < timeoutMs) {
                auto waitMs = timeoutMs - ms;
                impl_->ioCond_.wait_for(lock, std::chrono::milliseconds(waitMs));
            }
            else {
                return ResultEx<int>{ok, Result::error(QObject::tr("read timeout").toStdString())};
            }
        }
    }

    if (ok == size) {
        return ResultEx<int>{ok, Result::success()};
    }
    else {
        return ResultEx<int>{ok, Result::error(this->errorString())};
    }
}


// 读数据（只返回长度，不返回-1错误）
ResultEx<int>  IoConnection::readUntil(char *buf, int size, char match, int timeoutMs) {
    assertNotIoThread();

    int ok = 0;
    bool isMatched = false;
    {
        auto lock = hi_unique_lock(impl_->ioMutex_);
        auto start = std::chrono::steady_clock::now();
        while (ok < size) {
            if (impl_->isFinished_) break;
            int toRead = size - ok;
            if (toRead > (int)impl_->readBuffer_.size())
                toRead = (int)impl_->readBuffer_.size();

            // 检查匹配的字符串
            for (int i = 0; i < toRead; ++i) {
                if (impl_->readBuffer_[i] == match) {
                    toRead = i + 1;
                    isMatched = true;
                    break;
                }
            }

            memcpy(buf + ok, impl_->readBuffer_.data(), (size_t)toRead);
            ok += toRead;

            if (ok >= size || isMatched) break;

            // 已花费的时间
            auto now = std::chrono::steady_clock::now();
            auto duration = now - start;
            long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(duration).count();
            // 剩余时间
            if (timeoutMs == 0) {
                impl_->ioCond_.wait(lock);
            }
            else if (ms < timeoutMs) {
                auto waitMs = timeoutMs - ms;
                impl_->ioCond_.wait_for(lock, std::chrono::milliseconds(waitMs));
            }
            else {
                return ResultEx<int>{ok, Result::error(QObject::tr("read timeout").toStdString())};
            }
        }
    }

    if (ok == size || isMatched) {
        return ResultEx<int>{ok, Result::success()};
    }
    else {
        return ResultEx<int>{ok, Result::error(this->errorString())};
    }
}

// 写数据
ResultEx<int>  IoConnection::write(const char *buf, int size, int timeoutMs) {
    assertNotIoThread();

    auto start = std::chrono::steady_clock::now();
    auto writeOnce = [this, &start, &timeoutMs](const char *buf, int size) -> ResultEx<int> {

        std::optional<qint64> writeLen;

        {
            auto lock = hi_unique_lock(impl_->ioMutex_);
            impl_->writeLen_ = 0;
        }

        TlApplication::runInIoThread([=, &writeLen]() {
            QIODevice *ioDevice = getQIODevice();
            if (ioDevice) {
                LOG_DEBUG("write data: {}", toHex(buf, size));
                auto retLen = ioDevice->write(buf, size);
                if (retLen < 0) {
                    this->setErrorString(ioDevice->errorString().toStdString());
                    LOG_ERROR("write error: {}", this->errorString());
                }
                auto lock = hi_unique_lock(impl_->ioMutex_);
                writeLen = retLen;
                impl_->ioCond_.notify_all();
            }
        }, true);

        auto lock = hi_unique_lock(impl_->ioMutex_);
        while (!writeLen.has_value() || writeLen < 0 || impl_->writeLen_ < static_cast<size_t>(writeLen.value_or(0))) {
            if (impl_->isFinished_) break;

            auto now = std::chrono::steady_clock::now();
            auto duration = now - start;
            long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(duration).count();
            // 剩余时间
            if (timeoutMs == 0) {
                impl_->ioCond_.wait(lock);
            }
            else if (ms < timeoutMs) {
                auto waitMs = timeoutMs - ms;
                impl_->ioCond_.wait_for(lock, std::chrono::milliseconds(waitMs));
            }
            else {
                return {
                    (int)(writeLen.has_value() ? writeLen.value() : 0),
                    Result::error(QObject::tr("write timeout").toStdString())};
            }
        }

        // 这里不返回okLen，因为okLen只是一个等待指标，后续未必就不写
        return {
            (int)(writeLen.has_value() ? writeLen.value() : 0),
            Result::success()
        };
    };

    qint64 ok = 0;
    ResultEx<int> res;
    for (; ok < (qint64)size; ) {
        qint64 thisSize = (qint64)size - ok;
        res = writeOnce(buf + ok, thisSize);
        if (!res) return res;

        if (res.object_ > 0) {
            ok += res.object_;
        }
        else break;

        if (impl_->isFinished_) break;
    }

    if (ok == size) {
        return ResultEx<int>{(int)ok, Result::success()};
    }
    else {
        if (res.result_.empty() || res.result_)
            res.result_ = Result::error(this->errorString());
        return ResultEx<int>{(int)ok, res.result_};
    }
}


void IoConnection::Impl::init() {
    // 监听事件
    QIODevice *ioDevice = qioDevice_;
    if (!ioDevice) {
        return;
    }

    eventHolder_ += QTcpSocket::connect(ioDevice, &QIODevice::aboutToClose, [=]() {
        this->unInit();
    });

    eventHolder_ += QIODevice::connect(ioDevice, &QIODevice::bytesWritten, [=](qint64 bytes) {
        auto lock = hi_unique_lock(this->ioMutex_);
        this->writeLen_ += bytes;
        this->ioCond_.notify_all();
    });

    // 数据接收事件
    eventHolder_ += QIODevice::connect(ioDevice, &QIODevice::readyRead, [=]() {
        qint64 len = ioDevice->read(tempReaderBuffer_.data(), tempReaderBuffer_.size());

        if (len > 0) {
            std::string str(toHex(tempReaderBuffer_.data(), len));
            LOG_DEBUG("read data: {}", str);
#if 0
            if (str == "stop\n")
                thiz_->stopService();
#endif
            auto lock = hi_unique_lock(this->ioMutex_);
            size_t oldSize = this->readBuffer_.size();
            size_t newSize = oldSize + len;
#define MAX_READ_BUFFER_SIZE    (1024 * 1024 * 10)
            if (newSize >= MAX_READ_BUFFER_SIZE) {
                LOG_WARN("read buffer overflow: {}", newSize);
            }
            else {
                this->readBuffer_.resize(oldSize + len);
                std::copy(tempReaderBuffer_.begin(), tempReaderBuffer_.end(), readBuffer_.begin() + oldSize);
            }
            this->ioCond_.notify_all();
        }
    });
}

void IoConnection::Impl::unInit() {
    {
        auto lock = hi_unique_lock(this->ioMutex_);
        this->isFinished_ = true;
        this->ioCond_.notify_all();
    }
    eventHolder_.clear();
}


// 取消等待操作
void IoConnection::cancel() {
    {
        auto lock = hi_unique_lock(impl_->ioMutex_);
        impl_->isFinished_ = true;
        impl_->ioCond_.notify_all();
    }

    TlApplication::runInIoThread([=] {
        this->close();
    }, true);
}

// 强制关闭连接
void IoConnection::close() {
    assertIoThread();
    if (impl_->qioDevice_) {
        auto qioDevice = impl_->qioDevice_;
        impl_->qioDevice_ = nullptr;
        qioDevice->close();
    }
}

// 获取独占使用权的锁
hi_mutex &IoConnection::ownerMutex() {
    return impl_->ownerMutex_;
}

// 错误信息
void IoConnection::setErrorString(const std::string &errorString) {
    auto lock = hi_unique_lock(impl_->ioMutex_);;
    impl_->errorString_ = errorString;
}

std::string IoConnection::errorString() const {
    auto lock = hi_shared_lock(impl_->ioMutex_);
    return impl_->errorString_;
}


class IoDevice::Impl {
public:
    hi_shared_recursive_mutex ownerMutex_{ LOC };

    // 引用本设备的工具计数
    std::atomic<int> refCount_{ 0 };
};

IoDevice::IoDevice()
    : impl_(new Impl) {

}

IoDevice::~IoDevice() {
}

int IoDevice::fetchAddRef() {
    return impl_->refCount_.fetch_add(1);
}

int IoDevice::fetchSubRef() {
    return impl_->refCount_.fetch_sub(1);
}

class IoService::Impl {
public:
    // 服务端列表（QString = 监听接口:端口号）
    QMap<std::string, std::shared_ptr<IoTcpServer>> tcpServers_;

    // 客户端列表（QString = 本地地址:本地端口:远端地址:远端端口）
    QMap<std::string, std::shared_ptr<IoTcpClient>> tcpClients_;

    // 串口设备列表（QString = 设备路径）
    QMap<std::string, std::shared_ptr<IoSerialPort>> serialPorts_;

    // 增加一个tcp服务器
    std::shared_ptr<IoDevice> addTcpServer(const std::string &localAddress, int localPort);
    // 增加一个tcp客户端
    std::shared_ptr<IoDevice> addTcpClient(const std::string &deviceName, const std::string &peerAddress, int peerPort);
};

IoService::IoService()
    : impl_(new Impl) {

}

IoService::~IoService() {
}


// 查找全局服务配置
std::shared_ptr<TcpIpDevice> IoService::getConfig_TcpIpDevice(const std::shared_ptr<Project> &project, const std::string &deviceName) {
    std::string deviceName_ = deviceName;
    if (strStartWith(deviceName_, "T:"))
        deviceName_ = deviceName_.substr(2);

    auto varLock = hi_shared_lock(project->tcpIpDevices_);
    for (const auto &device : project->tcpIpDevices_) {
        if (device->deviceName_ == deviceName_)
            return device;
    }

    return nullptr;
}

// 查找全局串口配置
std::shared_ptr<SerialPortDevice> IoService::getConfig_SerialPortDevice(const std::shared_ptr<Project> &project, const std::string &deviceName) {
    std::string deviceName_ = deviceName;
    if (strStartWith(deviceName_, "S:"))
        deviceName_ = deviceName_.substr(2);

    auto varLock = hi_shared_lock(project->serialPortDevices_);
    for (const auto &device : project->serialPortDevices_) {
        if (device->deviceName_ == deviceName_)
            return device;
    }

    return nullptr;
}

// 增加一个tcp服务器
std::shared_ptr<IoDevice> IoService::Impl::addTcpServer(const std::string &localAddress, int localPort) {
    assertIoThread();
    const std::string &deviceId = fmt::format("tcpserver:{}:{}", localAddress, localPort);

    auto found = this->tcpServers_.find(deviceId);
    if (found != this->tcpServers_.end()) {
        // 服务已经存在
        (*found)->fetchAddRef();
        return (*found);
    }

    // 创建新的服务
    std::shared_ptr<IoTcpServer> tcpServer = std::make_shared<IoTcpServer>(localAddress, localPort);
    tcpServer->fetchAddRef();
    this->tcpServers_.insert(deviceId, tcpServer);

    tcpServer->startService();

    return tcpServer;
}

// 增加一个tcp客户端
std::shared_ptr<IoDevice> IoService::Impl::addTcpClient(const std::string &deviceName, const std::string &peerAddress, int peerPort) {
    assertIoThread();
    const std::string &deviceId = fmt::format("tcpclient:{}:{}:{}", deviceName, peerAddress, peerPort);

    auto found = this->tcpClients_.find(deviceId);
    if (found != this->tcpClients_.end()) {
        // 服务已经存在
        (*found)->fetchAddRef();
        return (*found);
    }

    // 创建新的服务
    std::shared_ptr<IoTcpClient> tcpClient = std::make_shared<IoTcpClient>(deviceName, peerAddress, peerPort);
    tcpClient->fetchAddRef();
    this->tcpClients_.insert(deviceId, tcpClient);

    tcpClient->startService();

    return tcpClient;
}


// 激活项目配置中的所有设备
std::vector<std::shared_ptr<IoDevice>> IoService::addAllDevices(const std::shared_ptr<Project> &project) {
    assertIoThread();
    std::vector<std::shared_ptr<IoDevice>> ioDevices;

    auto tcpIpDevices = hi_copy_locked(project->tcpIpDevices_);
    for (const std::shared_ptr<TcpIpDevice> &tcpIpDevice : tcpIpDevices)
        ioDevices.push_back(addTcpIpDevice(tcpIpDevice));

    auto serialPortDevices = hi_copy_locked(project->serialPortDevices_);
    for (const std::shared_ptr<SerialPortDevice> &serialPortDevice : serialPortDevices)
        ioDevices.push_back(addSerialPortDevice(serialPortDevice));

    return ioDevices;
}


// 增加一个tcp设备
std::shared_ptr<IoDevice> IoService::addTcpIpDevice(const std::shared_ptr<TcpIpDevice> &tcpIpDevice) {
    assertIoThread();
    if (tcpIpDevice->runAsServer_)
        return impl_->addTcpServer(tcpIpDevice->ipAddress_, tcpIpDevice->port_);
    else
        return impl_->addTcpClient(tcpIpDevice->deviceName_, tcpIpDevice->ipAddress_, tcpIpDevice->port_);
}

// 增加一个串口客户端
std::shared_ptr<IoDevice> IoService::addSerialPortDevice(const std::shared_ptr<SerialPortDevice> &serialPortDevice) {
    assertIoThread();
    const std::string &deviceId = fmt::format("serial:{}", serialPortDevice->devicePath_);

    auto found = impl_->serialPorts_.find(deviceId);
    if (found != impl_->serialPorts_.end()) {
        // 服务已经存在
        (*found)->fetchAddRef();
        return (*found);
    }

    // 创建新的服务
    std::shared_ptr<IoSerialPort> serialPort = std::make_shared<IoSerialPort>(serialPortDevice);
    serialPort->fetchAddRef();
    impl_->serialPorts_.insert(deviceId, serialPort);

    serialPort->startService();

    return serialPort;
}

// 删除一个io设备
void IoService::removeDevice(const std::shared_ptr<IoDevice> &ioDevice) {
    assertIoThread();
    {
        //检查是否为IoTcpServer类型
        const std::shared_ptr<IoTcpServer> &tcpServer = std::dynamic_pointer_cast<IoTcpServer>(ioDevice);
        if (tcpServer != nullptr) {
            int old = tcpServer->fetchSubRef();
            if (old <= 1) {
                // 停止tcp服务端
                tcpServer->stopService();
                const std::string &deviceId = tcpServer->deviceId();
                impl_->tcpServers_.remove(deviceId);
            }
        }
    }

    {
        // 检查是否为IoTcpClient类型
        const std::shared_ptr<IoTcpClient> &tcpClient = std::dynamic_pointer_cast<IoTcpClient>(ioDevice);
        if (tcpClient != nullptr) {
            int old = tcpClient->fetchSubRef();
            if (old <= 1) {
                // 停止tcp客户端
                tcpClient->stopService();
                const std::string &deviceId = tcpClient->deviceId();
                impl_->tcpClients_.remove(deviceId);
            }
        }
    }

    {
        // 检查是否为IoSerialPort类型
        const std::shared_ptr<IoSerialPort> &serialPort = std::dynamic_pointer_cast<IoSerialPort>(ioDevice);
        if (serialPort != nullptr) {
            int old = serialPort->fetchSubRef();
            if (old <= 1) {
                // 停止串口
                serialPort->stopService();
                const std::string &deviceId = serialPort->deviceId();
                impl_->serialPorts_.remove(deviceId);
            }
        }
    }

}


// 删除一组io设备
void IoService::removeDevices(const std::vector<std::shared_ptr<IoDevice>> &ioDevices) {
    assertIoThread();
    for (const std::shared_ptr<IoDevice> &ioDevice : ioDevices) {
        removeDevice(ioDevice);
    }
}


// 确保已经删除所有io设备
void IoService::checkUnremovedDevices() {
    if (impl_->tcpServers_.size() != 0) {
        LOG_ERROR("Unclosed tcp server = {}", impl_->tcpServers_.size());
        for (const auto &device : impl_->tcpServers_) {
            LOG_ERROR("Unclosed tcp server: {}", device->deviceId());
        }
    }

    if (impl_->tcpClients_.size() != 0) {
        LOG_ERROR("Unclosed tcp client = {}", impl_->tcpClients_.size());
        for (const auto &device : impl_->tcpClients_) {
            LOG_ERROR("Unclosed tcp client: {}", device->deviceId());
        }
    }

    if (impl_->serialPorts_.size() != 0) {
        LOG_ERROR("Unclosed serial port devices = {}", impl_->serialPorts_.size());
        for (const auto &device : impl_->serialPorts_) {
            LOG_ERROR("Unclosed serial port devices: {}", device->deviceId());
        }
    }
}


void assertIoThread() {
    if (QThread::currentThread() != TlApplication::ioThread().get()) {
        const std::string error = fmt::format("current thread {} is not io thread", std::this_thread::get_id());
        LOG_ERROR(error);
        throw std::runtime_error(error);
    }
}

void assertNotIoThread() {
    if (QThread::currentThread() == TlApplication::ioThread().get()) {
        const std::string error = fmt::format("current thread {} is io thread", std::this_thread::get_id());
        LOG_ERROR(error);
        throw std::runtime_error(error);
    }
}
