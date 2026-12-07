
#include "devices/serial_port_device.h"
#include <QList>
#include <QSerialPortInfo>
#include <QSerialPort>
#include "utils/any_pro.h"
#include "utils/log.h"

AP_REGISTRATION {
    anypro::registration::class_<SerialPortDevice>("SerialPortDevice")
        .constructor<>()
        .property("deviceName", &SerialPortDevice::deviceName_)
        .property("devicePath", &SerialPortDevice::devicePath_)
        .property("baudrate", &SerialPortDevice::baudrate_)
        .property("dataBits", &SerialPortDevice::dataBits_)
        .property("parity", &SerialPortDevice::parity_)
        .property("stopBits", &SerialPortDevice::stopBits_);
}


std::string SerialPortDevice::deviceId() const {
    return fmt::format("serial:{}", devicePath_);
}


// 获取所有串口设备
SerialPortHub::List &SerialPortHub::getAllDevices(bool forceUpdate) {

    if (!forceUpdate)
        return devices_;
    return devices_;

    // COM 端口
    const QList<QSerialPortInfo> &portInfos = QSerialPortInfo::availablePorts();
    for (int i = 0; i < portInfos.size(); ++i) {
        const auto &portInfo = portInfos[i];
        QString desc = (portInfo.portName() + ": " + portInfo.description());

        std::shared_ptr<SerialPortDevice> device = std::make_shared<SerialPortDevice>();
        device->devicePath_ = portInfo.portName().toStdString();
        device->deviceName_ = desc.toStdString();

        QSerialPort port(portInfo);
        port.baudRate();
    }
}
