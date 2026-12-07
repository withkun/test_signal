#pragma once
#ifndef INC_SERIAL_PORT_DEVICE_H_
#define INC_SERIAL_PORT_DEVICE_H_

#include <memory>
#include <string>
#include <vector>
#include "utils/lib_export.h"
#include "utils/singleton.h"
#include "utils/data_bind.h"


class EXPORTED SerialPortDevice :
    public std::enable_shared_from_this<SerialPortDevice> {

public:
    DataProperty<std::string> deviceName_; // 设备名
    DataProperty<std::string> devicePath_; // 设备路径
    DataProperty<int>         baudrate_;   // 波特率
    DataProperty<int>         dataBits_;   // 数据位: 4, 5, 6, 7, 8
    DataProperty<std::string> parity_;     // 奇偶:   "none", "odd", "even"
    DataProperty<std::string> stopBits_;   // 停止位: "1", "1.5", "2"

    std::string deviceId() const;
};


class EXPORTED SerialPortHub {
public:
    using List = std::vector<std::shared_ptr<SerialPortDevice>>;

    // 获取所有串口设备
    List &getAllDevices(bool forceUpdate);

private:
    // 仅能通过单例方法获取对象
    SerialPortHub();
    friend class Singleton<SerialPortHub>;

    // 所有串口设备列表
    List devices_;
};
#endif