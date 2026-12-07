#include "devices/tcpip_device.h"
#include "utils/var_type.h"
#include "utils/log.h"
#include "utils/any_pro.h"

AP_REGISTRATION
{
    anypro::registration::class_<TcpIpDevice>("TcpIpDevice")
        .constructor<>()
        .property("deviceName", &TcpIpDevice::deviceName_)
        .property("ipAddress", &TcpIpDevice::ipAddress_)
        .property("port", &TcpIpDevice::port_)
        .property("runAsServer", &TcpIpDevice::runAsServer_);
}


std::string TcpIpDevice::deviceId() const {
    if(runAsServer_)
        return fmt::format("tcpserver:{}:{}", ipAddress_, port_);
    else
        return fmt::format("tcpclient:{}:{}:{}", deviceName_, ipAddress_, port_);
}

