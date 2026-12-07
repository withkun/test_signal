#pragma once
#ifndef INC_IO_TCP_CLIENT_H_
#define INC_IO_TCP_CLIENT_H_

#include "devices/io_service.h"
#include <QTcpSocket>
#include <atomic>


class IoTcpClient : public IoDevice {
public:
    IoTcpClient(const std::string &deviceName, const std::string &peerAddress, int peerPort);
    virtual ~IoTcpClient();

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