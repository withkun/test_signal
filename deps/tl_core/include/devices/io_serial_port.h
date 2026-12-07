#pragma once
#ifndef INC_IO_SERIAL_PORT_H_
#define INC_IO_SERIAL_PORT_H_

#include "devices/io_service.h"
#include "devices/serial_port_device.h"
#include <atomic>


class IoSerialPort : public IoDevice {
public:
    IoSerialPort(const std::shared_ptr<SerialPortDevice> serialPortDevice);
    ~IoSerialPort();

    void startService() override;
    void stopService() override;

    std::string deviceId() override;
    // 等待连接(在非IO线程调用)
    std::vector<std::weak_ptr<IoConnection>> waitConnections(int timeoutMs) override;
    // 取消等待
    void cancel() override;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};
#endif
