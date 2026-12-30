#include "providers/LinuxHidTransport.h"

#include <QDir>
#include <QFile>
#include <QStringList>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <linux/hidraw.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace bw {

namespace {

bool hidDebugEnabled() {
    const QByteArray v = qgetenv("BW_DEBUG");
    return !v.isEmpty() && v != "0";
}

QByteArray hexPreview(std::span<const uint8_t> data, size_t maxBytes = 24) {
    QByteArray out;
    const size_t n = std::min(data.size(), maxBytes);
    out.reserve(static_cast<qsizetype>(n * 3 + 4));
    for (size_t i = 0; i < n; ++i) {
        if (i > 0) {
            out.append(' ');
        }
        char buf[4];
        std::snprintf(buf, sizeof(buf), "%02x", data[i]);
        out.append(buf);
    }
    if (data.size() > maxBytes) {
        out.append(" ...");
    }
    return out;
}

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
    PosixHidHandle(int fd, QString devPath) : m_fd(fd), m_devPath(std::move(devPath)) {}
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
        if (hidDebugEnabled()) {
            const int err = (n < 0) ? errno : 0;
            std::fprintf(stderr, "[hid] write %s (%zuB) -> %zd%s%s | %s\n",
                         m_devPath.toUtf8().constData(), data.size(), n,
                         err ? " errno=" : "", err ? std::strerror(err) : "",
                         hexPreview(data).constData());
        }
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
        if (hidDebugEnabled()) {
            const int err = (n < 0) ? errno : 0;
            const size_t got = (n > 0) ? static_cast<size_t>(n) : 0;
            std::fprintf(stderr, "[hid] read %s -> %zd%s%s | %s\n",
                         m_devPath.toUtf8().constData(), n,
                         err ? " errno=" : "", err ? std::strerror(err) : "",
                         hexPreview(out.first(got)).constData());
        }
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
        if (hidDebugEnabled()) {
            const int err = (r < 0) ? errno : 0;
            std::fprintf(stderr, "[hid] SFEATURE %s (%zuB) -> %d%s%s | %s\n",
                         m_devPath.toUtf8().constData(), data.size(), r,
                         err ? " errno=" : "", err ? std::strerror(err) : "",
                         hexPreview(data).constData());
        }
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
        if (hidDebugEnabled()) {
            const int err = (r < 0) ? errno : 0;
            const size_t got = (r > 0) ? std::min<size_t>(static_cast<size_t>(r), buf.size()) : 0;
            // Skip spamming empty 0xFF poll replies from Realtek bridge unless error
            const bool isEmptyAcbPoll = (got >= 2 && buf[0] == 0x06 && buf[1] == 0xFF);
            if (!isEmptyAcbPoll) {
                std::fprintf(stderr, "[hid] GFEATURE %s (%zuB) -> %d%s%s | %s\n",
                             m_devPath.toUtf8().constData(), buf.size(), r,
                             err ? " errno=" : "", err ? std::strerror(err) : "",
                             hexPreview(buf.first(got)).constData());
            }
        }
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
        if (hidDebugEnabled()) {
            const int err = (r < 0) ? errno : 0;
            std::fprintf(stderr, "[hid] SOUTPUT %s (%zuB) -> %d%s%s | %s\n",
                         m_devPath.toUtf8().constData(), data.size(), r,
                         err ? " errno=" : "", err ? std::strerror(err) : "",
                         hexPreview(data).constData());
        }
        if (r < 0) {
            return -errno;
        }
        return r;
    }

private:
    int m_fd = -1;
    QString m_devPath;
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
        const int err = errno;
        if (hidDebugEnabled()) {
            std::fprintf(stderr, "[hid] open %s failed: %s (%d)\n",
                         devPath.toUtf8().constData(), std::strerror(err), err);
        }
        if (errnoOut) {
            *errnoOut = err;
        }
        return nullptr;
    }
    if (hidDebugEnabled()) {
        std::fprintf(stderr, "[hid] open %s ok (fd=%d)\n", devPath.toUtf8().constData(), fd);
    }
    if (errnoOut) {
        *errnoOut = 0;
    }
    return std::make_unique<PosixHidHandle>(fd, devPath);
}

} // namespace bw
