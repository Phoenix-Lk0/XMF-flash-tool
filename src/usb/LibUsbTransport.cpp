#include "LibUsbTransport.h"

#include <libusb.h>

#include <QElapsedTimer>
#include <QList>

#include <algorithm>
#include <limits>

namespace gf::usb {
namespace {

constexpr int kMaxTransferSize = 4 * 1024 * 1024;
constexpr int kMaxReadAllSize = 8 * 1024 * 1024;

class LibUsbContext {
public:
    LibUsbContext()
        : m_error(libusb_init(&m_context))
    {
    }

    ~LibUsbContext()
    {
        if (m_context)
            libusb_exit(m_context);
    }

    libusb_context* get() const { return m_context; }
    int error() const { return m_error; }

private:
    libusb_context* m_context = nullptr;
    int m_error = LIBUSB_ERROR_OTHER;
};

LibUsbContext& usbContext()
{
    static LibUsbContext context;
    return context;
}

QString libusbError(int code)
{
    const char* name = libusb_error_name(code);
    return QString::fromLatin1(name ? name : "unknown libusb error");
}

QString identityText(const PortInfo& port)
{
    return QStringLiteral("%1:%2 (VID_%3&PID_%4)")
        .arg(port.busNumber)
        .arg(port.address)
        .arg(port.vid, 4, 16, QLatin1Char('0'))
        .arg(port.pid, 4, 16, QLatin1Char('0'))
        .toUpper();
}

bool selectBulkEndpoints(const libusb_config_descriptor* config, int* interfaceNumber,
                         int* alternateSetting, quint8* inEndpoint, quint8* outEndpoint)
{
    for (uint i = 0; i < config->bNumInterfaces; ++i) {
        const libusb_interface& interface = config->interface[i];
        for (int alt = 0; alt < interface.num_altsetting; ++alt) {
            const libusb_interface_descriptor& descriptor = interface.altsetting[alt];
            quint8 in = 0;
            quint8 out = 0;
            for (uint endpoint = 0; endpoint < descriptor.bNumEndpoints; ++endpoint) {
                const libusb_endpoint_descriptor& candidate = descriptor.endpoint[endpoint];
                if ((candidate.bmAttributes & LIBUSB_TRANSFER_TYPE_MASK)
                    != LIBUSB_TRANSFER_TYPE_BULK) {
                    continue;
                }
                if ((candidate.bEndpointAddress & LIBUSB_ENDPOINT_DIR_MASK) == LIBUSB_ENDPOINT_IN) {
                    if (!in)
                        in = candidate.bEndpointAddress;
                } else if (!out) {
                    out = candidate.bEndpointAddress;
                }
            }
            if (in && out) {
                *interfaceNumber = descriptor.bInterfaceNumber;
                *alternateSetting = descriptor.bAlternateSetting;
                *inEndpoint = in;
                *outEndpoint = out;
                return true;
            }
        }
    }
    return false;
}

} // namespace

LibUsbTransport::LibUsbTransport() = default;

LibUsbTransport::~LibUsbTransport()
{
    close();
}

bool LibUsbTransport::open(const PortInfo& port)
{
    close();
    m_error.clear();

    if (!usbContext().get()) {
        setError(QStringLiteral("初始化 libusb 失败：%1").arg(libusbError(usbContext().error())));
        return false;
    }
    if (port.busNumber <= 0 || port.address <= 0 || port.chipHint.isEmpty()) {
        setError(QStringLiteral("USB 设备标识无效"));
        return false;
    }

    libusb_device** devices = nullptr;
    const ssize_t count = libusb_get_device_list(usbContext().get(), &devices);
    if (count < 0) {
        setError(QStringLiteral("枚举 USB 设备失败：%1").arg(libusbError(int(count))));
        return false;
    }

    libusb_device* match = nullptr;
    for (ssize_t i = 0; i < count; ++i) {
        libusb_device* device = devices[i];
        if (int(libusb_get_bus_number(device)) != port.busNumber
            || int(libusb_get_device_address(device)) != port.address) {
            continue;
        }
        libusb_device_descriptor descriptor{};
        if (libusb_get_device_descriptor(device, &descriptor) == LIBUSB_SUCCESS
            && descriptor.idVendor == port.vid && descriptor.idProduct == port.pid) {
            match = device;
            break;
        }
    }

    int result = LIBUSB_ERROR_NO_DEVICE;
    if (match)
        result = libusb_open(match, &m_handle);
    libusb_free_device_list(devices, 1);
    if (!match) {
        setError(QStringLiteral("USB 设备已断开或地址已变化：%1").arg(identityText(port)));
        return false;
    }
    if (result != LIBUSB_SUCCESS) {
        setError(QStringLiteral("打开 USB 设备失败：%1（检查 udev 权限）")
                     .arg(libusbError(result)));
        return false;
    }

    libusb_config_descriptor* config = nullptr;
    result = libusb_get_active_config_descriptor(libusb_get_device(m_handle), &config);
    if (result != LIBUSB_SUCCESS) {
        result = libusb_get_config_descriptor(libusb_get_device(m_handle), 0, &config);
        if (result != LIBUSB_SUCCESS) {
            setError(QStringLiteral("读取 USB 配置失败：%1").arg(libusbError(result)));
            close();
            return false;
        }
        int activeConfiguration = 0;
        if (libusb_get_configuration(m_handle, &activeConfiguration) == LIBUSB_SUCCESS
            && activeConfiguration != config->bConfigurationValue) {
            result = libusb_set_configuration(m_handle, config->bConfigurationValue);
            if (result != LIBUSB_SUCCESS) {
                setError(QStringLiteral("设置 USB 配置失败：%1").arg(libusbError(result)));
                libusb_free_config_descriptor(config);
                close();
                return false;
            }
        }
    }

    const bool endpointsFound =
        selectBulkEndpoints(config, &m_interfaceNumber, &m_alternateSetting,
                            &m_inEndpoint, &m_outEndpoint);
    libusb_free_config_descriptor(config);
    if (!endpointsFound) {
        setError(QStringLiteral("USB 设备没有可用的批量 IN/OUT 端点"));
        close();
        return false;
    }

    const int active = libusb_kernel_driver_active(m_handle, m_interfaceNumber);
    if (active == 1) {
        result = libusb_detach_kernel_driver(m_handle, m_interfaceNumber);
        if (result != LIBUSB_SUCCESS) {
            setError(QStringLiteral("分离 USB 内核驱动失败：%1").arg(libusbError(result)));
            close();
            return false;
        }
        m_detachedKernelDriver = true;
    } else if (active < 0 && active != LIBUSB_ERROR_NOT_SUPPORTED) {
        setError(QStringLiteral("检查 USB 内核驱动失败：%1").arg(libusbError(active)));
        close();
        return false;
    }

    result = libusb_claim_interface(m_handle, m_interfaceNumber);
    if (result != LIBUSB_SUCCESS) {
        setError(QStringLiteral("占用 USB 接口失败：%1").arg(libusbError(result)));
        close();
        return false;
    }
    m_claimed = true;

    if (m_alternateSetting != 0) {
        result = libusb_set_interface_alt_setting(m_handle, m_interfaceNumber, m_alternateSetting);
        if (result != LIBUSB_SUCCESS) {
            setError(QStringLiteral("选择 USB alternate setting 失败：%1")
                         .arg(libusbError(result)));
            close();
            return false;
        }
    }

    return true;
}

void LibUsbTransport::close()
{
    if (!m_handle)
        return;
    if (m_claimed)
        libusb_release_interface(m_handle, m_interfaceNumber);
    if (m_detachedKernelDriver)
        libusb_attach_kernel_driver(m_handle, m_interfaceNumber);
    libusb_close(m_handle);
    m_handle = nullptr;
    m_interfaceNumber = -1;
    m_alternateSetting = 0;
    m_inEndpoint = 0;
    m_outEndpoint = 0;
    m_claimed = false;
    m_detachedKernelDriver = false;
}

bool LibUsbTransport::isOpen() const
{
    return m_handle && m_claimed;
}

qint64 LibUsbTransport::write(const QByteArray& data, int timeoutMs)
{
    if (!isOpen()) {
        setError(QStringLiteral("USB 设备未打开"));
        return -1;
    }

    qint64 offset = 0;
    while (offset < data.size()) {
        const int length = int(std::min<qint64>(data.size() - offset, kMaxTransferSize));
        int transferred = 0;
        const int result = libusb_bulk_transfer(
            m_handle, m_outEndpoint,
            reinterpret_cast<unsigned char*>(const_cast<char*>(data.constData() + offset)),
            length, &transferred, static_cast<unsigned int>(std::max(timeoutMs, 1)));
        offset += transferred;
        if (result != LIBUSB_SUCCESS) {
            setError(QStringLiteral("USB 写入失败：%1").arg(libusbError(result)));
            return offset > 0 ? offset : -1;
        }
        if (transferred == 0)
            break;
    }
    return offset;
}

QByteArray LibUsbTransport::read(qint64 maxSize, int timeoutMs)
{
    if (!isOpen()) {
        setError(QStringLiteral("USB 设备未打开"));
        return {};
    }
    if (maxSize <= 0)
        return {};

    const int length = int(std::min<qint64>(maxSize, kMaxTransferSize));
    QByteArray buffer(length, Qt::Uninitialized);
    int transferred = 0;
    const int result = libusb_bulk_transfer(
        m_handle, m_inEndpoint, reinterpret_cast<unsigned char*>(buffer.data()), length,
        &transferred, static_cast<unsigned int>(std::max(timeoutMs, 1)));
    if (result != LIBUSB_SUCCESS && transferred == 0) {
        setError(QStringLiteral("USB 读取失败：%1").arg(libusbError(result)));
        return {};
    }
    if (result != LIBUSB_SUCCESS)
        setError(QStringLiteral("USB 读取失败：%1").arg(libusbError(result)));
    buffer.truncate(transferred);
    return buffer;
}

bool LibUsbTransport::controlTransfer(quint8 requestType, quint8 request, quint16 value,
                                      quint16 index, const QByteArray& data, QByteArray* response,
                                      int timeoutMs)
{
    if (!isOpen()) {
        setError(QStringLiteral("USB 设备未打开"));
        return false;
    }
    if (data.size() > std::numeric_limits<quint16>::max()) {
        setError(QStringLiteral("USB 控制传输数据超过协议长度"));
        return false;
    }

    const bool directionIn = (requestType & LIBUSB_ENDPOINT_DIR_MASK) == LIBUSB_ENDPOINT_IN;
    QByteArray buffer = data;
    if (directionIn && response)
        buffer.resize(data.size());
    const int result = libusb_control_transfer(
        m_handle, requestType, request, value, index,
        buffer.isEmpty() ? nullptr : reinterpret_cast<unsigned char*>(buffer.data()),
        quint16(data.size()), static_cast<unsigned int>(std::max(timeoutMs, 1)));
    if (result < 0) {
        setError(QStringLiteral("USB 控制传输失败：%1").arg(libusbError(result)));
        return false;
    }
    if (response && directionIn) {
        buffer.truncate(result);
        *response = buffer;
    }
    return true;
}

QByteArray LibUsbTransport::readAll(int timeoutMs)
{
    QByteArray out;
    QElapsedTimer timer;
    timer.start();
    while (out.size() < kMaxReadAllSize) {
        const qint64 remaining = qint64(timeoutMs) - timer.elapsed();
        if (remaining <= 0 && !out.isEmpty())
            break;
        const QByteArray chunk =
            read(std::min<qsizetype>(kMaxTransferSize, kMaxReadAllSize - out.size()),
                 int(std::max<qint64>(remaining, 1)));
        if (chunk.isEmpty())
            break;
        out.append(chunk);
    }
    return out;
}

QString LibUsbTransport::errorString() const
{
    return m_error;
}

void LibUsbTransport::setError(const QString& message)
{
    m_error = message;
}

QList<PortInfo> enumerateFlashPorts()
{
    QList<PortInfo> ports;
    if (!usbContext().get())
        return ports;

    libusb_device** devices = nullptr;
    const ssize_t count = libusb_get_device_list(usbContext().get(), &devices);
    if (count < 0)
        return ports;

    for (ssize_t i = 0; i < count; ++i) {
        libusb_device_descriptor descriptor{};
        if (libusb_get_device_descriptor(devices[i], &descriptor) != LIBUSB_SUCCESS)
            continue;

        const QString hint = chipHintForIds(descriptor.idVendor, descriptor.idProduct);
        if (hint.isEmpty())
            continue;

        PortInfo port;
        port.vid = descriptor.idVendor;
        port.pid = descriptor.idProduct;
        port.chipHint = hint;
        port.busNumber = int(libusb_get_bus_number(devices[i]));
        port.address = int(libusb_get_device_address(devices[i]));
        port.devicePath = QStringLiteral("libusb:%1:%2").arg(port.busNumber).arg(port.address);
        port.portName = identityText(port);
        port.description = QStringLiteral("%1 (%2)").arg(port.portName, hint);
        ports.append(port);
    }

    libusb_free_device_list(devices, 1);
    return ports;
}

} // namespace gf::usb
