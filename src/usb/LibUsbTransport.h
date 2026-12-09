#pragma once

#include "UsbTransport.h"

struct libusb_device_handle;

namespace gf::usb {

class LibUsbTransport final : public IUsbTransport {
public:
    LibUsbTransport();
    ~LibUsbTransport() override;

    bool open(const PortInfo& port) override;
    void close() override;
    bool isOpen() const override;
    qint64 write(const QByteArray& data, int timeoutMs = 5000) override;
    QByteArray read(qint64 maxSize, int timeoutMs = 5000) override;
    bool controlTransfer(quint8 requestType, quint8 request, quint16 value, quint16 index,
                         const QByteArray& data, QByteArray* response = nullptr,
                         int timeoutMs = 5000) override;
    QByteArray readAll(int timeoutMs = 100) override;
    QString errorString() const override;

private:
    void setError(const QString& message);

    libusb_device_handle* m_handle = nullptr;
    int m_interfaceNumber = -1;
    int m_alternateSetting = 0;
    quint8 m_inEndpoint = 0;
    quint8 m_outEndpoint = 0;
    bool m_claimed = false;
    bool m_detachedKernelDriver = false;
    QString m_error;
};

} // namespace gf::usb
