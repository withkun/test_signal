#pragma once
#ifndef INC_TCPIP_DEVICE_H_
#define INC_TCPIP_DEVICE_H_

#include <memory>
#include <string>
#include <vector>
#include "utils/lib_export.h"
#include "utils/singleton.h"
#include "utils/data_bind.h"


class EXPORTED TcpIpDevice :
    public std::enable_shared_from_this<TcpIpDevice> {

public:
    DataProperty<bool>        runAsServer_;// false: 当作客户端运行 / true: 当作服务器运行
    DataProperty<std::string> deviceName_; // 设备名
    DataProperty<std::string> ipAddress_;  // ip 地址
    DataProperty<int>         port_;       // 端口号

    std::string deviceId() const;
};


class EXPORTED TcpIpDeviceHub {
public:
    using List = std::vector<std::shared_ptr<TcpIpDevice>>;

    // 所有TCP/IP设备列表
    List devices_;

private:
    // 仅能通过单例方法获取对象
    TcpIpDeviceHub();
    friend class Singleton<TcpIpDeviceHub>;

};
#endif