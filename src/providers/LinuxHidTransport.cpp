#include "providers/LinuxHidTransport.h"

#include <QDir>
#include <QFile>
#include <QStringList>

#include <cerrno>
#include <fcntl.h>
#include <linux/hidraw.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace bw {

namespace {

bool parseHidIdLine(const QString &ueventText, uint16_t &vid, uint16_t &pid, QString &hidName) {
    bool foundId = false;
    const QStringList lines = ueventText.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        if (line.startsWith(QLatin1String("HID_ID="))) {
            const QStringList parts = line.mid(7).split(QLatin1Char(':'));
            if (parts.size() >= 3) {
                bool okV = false;
                bool okP = false;
                const uint v = parts[1].toUInt(&okV, 16);
                const uint p = parts[2].toUInt(&okP, 16);
                if (okV && okP && v <= 0xFFFF && p <= 0xFFFF) {
                    vid = static_cast<uint16_t>(v);
                    pid = static_cast<uint16_t>(p);
                    foundId = true;
                }
            }
        } else if (line.startsWith(QLatin1String("HID_NAME="))) {
            hidName = line.mid(9).trimmed();
        }
    }
    return foundId;
}

class PosixHidHandle : public IHidHandle {
public:
    explicit PosixHidHandle(int fd) : m_fd(fd) {}
    ~PosixHidHandle() override {
        if (m_fd >= 0) {
            ::close(m_fd);
            m_fd = -1;
        }
    }

    int writeReport(std::span<const uint8_t> data) override {
        if (m_fd < 0) {
            return -EBADF;
        }
        const ssize_t n = ::write(m_fd, data.data(), data.size());
        if (n < 0) {
            return -errno;
        }
        return static_cast<int>(n);
    }

    int readReport(std::span<uint8_t> out, int timeoutMs) override {
        if (m_fd < 0) {
            return -EBADF;
        }
        struct pollfd pfd{};
        pfd.fd = m_fd;
        pfd.events = POLLIN;
        const int pr = ::poll(&pfd, 1, timeoutMs);
        if (pr == 0) {
            return 0;
        }
        if (pr < 0) {
            if (errno == EINTR) {
                return 0;
            }
            return -errno;
        }
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            return -ENODEV;
        }
        const ssize_t n = ::read(m_fd, out.data(), out.size());
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return 0;
            }
            return -errno;
        }
        return static_cast<int>(n);
    }

    int sendFeatureReport(std::span<const uint8_t> data) override {
        if (m_fd < 0) {
            return -EBADF;
        }
        const int r = ::ioctl(m_fd, HIDIOCSFEATURE(data.size()), const_cast<uint8_t *>(data.data()));
        if (r < 0) {
            return -errno;
        }
        return r;
    }

    int getFeatureReport(std::span<uint8_t> buf) override {
        if (m_fd < 0) {
            return -EBADF;
        }
        const int r = ::ioctl(m_fd, HIDIOCGFEATURE(buf.size()), buf.data());
        if (r < 0) {
            return -errno;
        }
        return r;
    }

    int sendOutputReport(std::span<const uint8_t> data) override {
        if (m_fd < 0) {
            return -EBADF;
        }
        const int r = ::ioctl(m_fd, HIDIOCSOUTPUT(data.size()), const_cast<uint8_t *>(data.data()));
        if (r < 0) {
            return -errno;
        }
        return r;
    }

private:
    int m_fd = -1;
};

} // namespace

QList<HidNodeInfo> LinuxHidTransport::enumerateNodes() {
    QList<HidNodeInfo> result;
    QDir sysDir(QStringLiteral("/sys/class/hidraw"));
    if (!sysDir.exists()) {
        return result;
    }

    const QStringList entries = sysDir.entryList({QStringLiteral("hidraw*")}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &name : entries) {
        const QString base = sysDir.filePath(name);
        QFile ueventFile(base + QStringLiteral("/device/uevent"));
        if (!ueventFile.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QString ueventText = QString::fromUtf8(ueventFile.readAll());

        HidNodeInfo info;
        if (!parseHidIdLine(ueventText, info.vendorId, info.productId, info.hidName)) {
            continue;
        }

        QFile descFile(base + QStringLiteral("/device/report_descriptor"));
        if (descFile.open(QIODevice::ReadOnly)) {
            info.reportDescriptor = descFile.readAll();
        }

        info.devPath = QStringLiteral("/dev/") + name;
        const QByteArray devPathBytes = QFile::encodeName(info.devPath);
        info.readableWritable = (::access(devPathBytes.constData(), R_OK | W_OK) == 0);
        result.append(info);
    }
    return result;
}

std::unique_ptr<IHidHandle> LinuxHidTransport::openNode(const QString &devPath, int *errnoOut) {
    const QByteArray encoded = QFile::encodeName(devPath);
    const int fd = ::open(encoded.constData(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        if (errnoOut) {
            *errnoOut = errno;
        }
        return nullptr;
    }
    if (errnoOut) {
        *errnoOut = 0;
    }
    return std::make_unique<PosixHidHandle>(fd);
}

} // namespace bw
