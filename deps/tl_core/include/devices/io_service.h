#pragma once
#ifndef INC_IO_SERVICE_H_
#define INC_IO_SERVICE_H_

#include "utils/lib_export.h"
#include "utils/var_lock.h"
#include "ui/tl_application.h"
#include "types/project.h"
#include "types/result.h"
#include "serial_port_device.h"
#include "tcpip_device.h"
#include <memory>
#include <QObject>
#include <QIODevice>

// 由于QT的异步机制，除特别标注外，所有函数都应该在界面线程中运行


class EXPORTED IoConnection : public std::enable_shared_from_this<IoConnection> {
public:
    IoConnection(QIODevice *qioDevice);
    virtual ~IoConnection();
    // 获取qt设备指针
    QIODevice *getQIODevice();
    void setQIODevice(QIODevice *qioDevice);

    // 以下函数均在非IO线程调用  

    // 清除缓存 
    void clearCache();
    // 读数据（返回长度和错误信息）  
    ResultEx<int> read(char *buf, int size, int timeoutMs);
    // 读数据（返回长度和错误信息）  
    ResultEx<int> readUntil(char *buf, int size, char match, int timeoutMs);
    // 写数据（返回长度和错误信息）  
    ResultEx<int> write(const char *buf, int size, int timeoutMs);

    // 取消等待操作  
    void cancel();

    // 强制关闭连接
    void close();

    // 获取独占使用权的锁  
    hi_mutex &ownerMutex();

    // 错误信息  
    void setErrorString(const std::string &errorString);
    std::string errorString() const;
private:
    class EXPORTED Impl;
    std::unique_ptr<Impl> impl_;
};

class EXPORTED IoDevice {
public:
    IoDevice();
    virtual ~IoDevice();

    // 增加引用计数
    virtual int fetchAddRef();
    // 减少引用计数（并不会自动删除对象）
    virtual int fetchSubRef();

    // 启动设备io服务
    virtual void startService() = 0;
    // 停止设备io服务
    virtual void stopService() = 0;

    // 设备id
    virtual std::string deviceId() = 0;
    // 等待连接（在非IO线程调用）  
    virtual std::vector<std::weak_ptr<IoConnection>> waitConnections(int timeoutMs) = 0;

    // 取消等待  
    virtual void cancel() = 0;

    // 设备状态
    DataProperty<std::string> state_;
    
private:
    class EXPORTED Impl;
    std::unique_ptr<Impl> impl_;
};

class EXPORTED IoService {
public:
    IoService();
    virtual ~IoService();
    IoService(IoService &) = delete;

    // 查找全局服务配置
    static std::shared_ptr<TcpIpDevice> getConfig_TcpIpDevice(const std::shared_ptr<Project> &project, const std::string &deviceName);
    // 查找全局串口配置
    static std::shared_ptr<SerialPortDevice> getConfig_SerialPortDevice(const std::shared_ptr<Project> &project, const std::string &deviceName);

    // 激活项目配置中的所有设备
    std::vector<std::shared_ptr<IoDevice>> addAllDevices(const std::shared_ptr<Project> &project);

    // 激活一个tcp设备
    std::shared_ptr<IoDevice> addTcpIpDevice(const std::shared_ptr<TcpIpDevice> &tcpIpDevice);
    // 激活一个串口客户端
    std::shared_ptr<IoDevice> addSerialPortDevice(const std::shared_ptr<SerialPortDevice> &serialPortDevice);

    // 删除一个io设备
    void removeDevice(const std::shared_ptr<IoDevice> &ioDevice);
    // 删除一组io设备
    void removeDevices(const std::vector<std::shared_ptr<IoDevice>> &ioDevices);

    // 确保已经删除所有io设备
    void checkUnremovedDevices();
private:
    class EXPORTED Impl;
    std::unique_ptr<Impl> impl_;
};

EXPORTED void assertIoThread();
EXPORTED void assertNotIoThread();
#endif
