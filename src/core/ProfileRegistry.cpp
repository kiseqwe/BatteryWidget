#include "core/ProfileRegistry.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QStandardPaths>
#include <algorithm>

namespace bw {

namespace {

bool parseHexUint16(const QString &raw, uint16_t &out) {
    QString s = raw.trimmed();
    if (s.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
        s = s.mid(2);
    }
    if (s.isEmpty() || s.size() > 4) {
        return false;
    }
    bool ok = false;
    const uint val = s.toUInt(&ok, 16);
    if (!ok || val > 0xFFFF) {
        return false;
    }
    out = static_cast<uint16_t>(val);
    return true;
}

bool parseHexBytes(const QString &raw, QByteArray &out) {
    QString cleaned;
    cleaned.reserve(raw.size());
    for (const QChar ch : raw) {
        if (ch.isSpace() || ch == QLatin1Char(':') || ch == QLatin1Char('-')) {
            continue;
        }
        if (!((ch >= QLatin1Char('0') && ch <= QLatin1Char('9')) ||
              (ch >= QLatin1Char('a') && ch <= QLatin1Char('f')) ||
              (ch >= QLatin1Char('A') && ch <= QLatin1Char('F')))) {
            return false;
        }
        cleaned.append(ch);
    }
    if (cleaned.isEmpty() || (cleaned.size() % 2) != 0) {
        return false;
    }
    out = QByteArray::fromHex(cleaned.toLatin1());
    return !out.isEmpty();
}

} // namespace

std::optional<DeviceProfile> ProfileRegistry::parseProfileJson(const QByteArray &jsonBytes,
                                                               QString *errorOut) {
    auto fail = [&](const QString &msg) -> std::optional<DeviceProfile> {
        if (errorOut) {
            *errorOut = msg;
        }
        return std::nullopt;
    };

    QJsonParseError parseErr;
    const QJsonDocument doc = QJsonDocument::fromJson(jsonBytes, &parseErr);
    if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
        return fail(QStringLiteral("Invalid JSON: %1").arg(parseErr.errorString()));
    }

    const QJsonObject obj = doc.object();
    DeviceProfile p;
    p.id = obj.value(QStringLiteral("id")).toString().trimmed();
    p.name = obj.value(QStringLiteral("name")).toString().trimmed();
    p.icon = iconTypeFromString(obj.value(QStringLiteral("icon")).toString());
    p.protocol = obj.value(QStringLiteral("protocol")).toString().trimmed().toLower();

    if (p.id.isEmpty() || p.name.isEmpty()) {
        return fail(QStringLiteral("Missing required 'id' or 'name'"));
    }
    if (p.protocol != QLatin1String("compx_17b") && p.protocol != QLatin1String("hid_template")) {
        return fail(QStringLiteral("Unsupported protocol: %1").arg(p.protocol));
    }

    const QJsonArray matchArr = obj.value(QStringLiteral("match")).toArray();
    if (matchArr.isEmpty()) {
        return fail(QStringLiteral("Missing or empty 'match' array"));
    }

    for (const QJsonValue &mv : matchArr) {
        if (!mv.isObject()) {
            return fail(QStringLiteral("Invalid match entry"));
        }
        const QJsonObject mo = mv.toObject();
        HidMatchRule rule;
        if (!parseHexUint16(mo.value(QStringLiteral("vendor_id")).toString(), rule.vendorId)) {
            return fail(QStringLiteral("Invalid vendor_id in match"));
        }
        const QJsonArray pids = mo.value(QStringLiteral("product_ids")).toArray();
        if (pids.isEmpty()) {
            return fail(QStringLiteral("Missing product_ids in match"));
        }
        for (const QJsonValue &pv : pids) {
            uint16_t pid = 0;
            if (!parseHexUint16(pv.toString(), pid)) {
                return fail(QStringLiteral("Invalid product_id in match"));
            }
            rule.productIds.append(pid);
        }
        const int rid = mo.value(QStringLiteral("report_id")).toInt(-1);
        if (rid < 0 || rid > 255) {
            return fail(QStringLiteral("Invalid report_id in match"));
        }
        rule.reportId = static_cast<uint8_t>(rid);

        if (mo.contains(QStringLiteral("usage_page")) && !mo.value(QStringLiteral("usage_page")).isNull()) {
            uint16_t up = 0;
            if (!parseHexUint16(mo.value(QStringLiteral("usage_page")).toString(), up)) {
                return fail(QStringLiteral("Invalid usage_page in match"));
            }
            rule.usagePage = up;
        }
        rule.wired = mo.value(QStringLiteral("wired")).toBool(false);
        rule.skipOnlineCheck = mo.value(QStringLiteral("skip_online_check")).toBool(false);
        p.match.append(rule);
    }

    for (const QJsonValue &cv : obj.value(QStringLiteral("capabilities")).toArray()) {
        const QString c = cv.toString().trimmed();
        if (!c.isEmpty()) {
            p.capabilities.append(c);
        }
    }

    p.hubUrl = obj.value(QStringLiteral("hub_url")).toString().trimmed();
    p.pollBatterySec = std::max(1, obj.value(QStringLiteral("poll_battery_sec")).toInt(5));
    p.pollSettingsSec = std::max(1, obj.value(QStringLiteral("poll_settings_sec")).toInt(15));

    if (p.protocol == QLatin1String("hid_template")) {
        const QString tr = obj.value(QStringLiteral("transport")).toString(QStringLiteral("output")).trimmed().toLower();
        if (tr == QLatin1String("output")) {
            p.transport = HidTransportMode::OutputInput;
        } else if (tr == QLatin1String("feature")) {
            p.transport = HidTransportMode::Feature;
        } else {
            return fail(QStringLiteral("Unsupported transport: %1").arg(tr));
        }

        if (!parseHexBytes(obj.value(QStringLiteral("request_hex")).toString(), p.requestBytes)) {
            return fail(QStringLiteral("Missing or invalid request_hex"));
        }

        const QString cs = obj.value(QStringLiteral("checksum")).toString(QStringLiteral("none")).trimmed().toLower();
        if (cs == QLatin1String("none")) {
            p.checksum = ChecksumKind::None;
        } else if (cs == QLatin1String("compx_55")) {
            p.checksum = ChecksumKind::Compx55;
        } else if (cs == QLatin1String("xor")) {
            p.checksum = ChecksumKind::Xor;
        } else {
            return fail(QStringLiteral("Unsupported checksum: %1").arg(cs));
        }

        p.responseMinLen = std::max(0, obj.value(QStringLiteral("response_min_len")).toInt(0));

        const QJsonObject matchBytesObj = obj.value(QStringLiteral("response_match_bytes")).toObject();
        for (auto it = matchBytesObj.constBegin(); it != matchBytesObj.constEnd(); ++it) {
            bool okKey = false;
            const int offset = it.key().toInt(&okKey);
            const int val = it.value().toInt(-1);
            if (!okKey || offset < 0 || val < 0 || val > 255) {
                return fail(QStringLiteral("Invalid response_match_bytes entry"));
            }
            p.responseMatchBytes.insert(offset, static_cast<uint8_t>(val));
        }

        const QJsonValue battVal = obj.value(QStringLiteral("battery_offset"));
        if (!battVal.isDouble() || battVal.toInt(-1) < 0) {
            return fail(QStringLiteral("Missing or invalid battery_offset"));
        }
        p.batteryOffset = battVal.toInt();

        if (obj.contains(QStringLiteral("online_offset")) && obj.value(QStringLiteral("online_offset")).isDouble()) {
            const int off = obj.value(QStringLiteral("online_offset")).toInt(-1);
            const int val = obj.value(QStringLiteral("online_value")).toInt(-1);
            if (off < 0 || val < 0 || val > 255) {
                return fail(QStringLiteral("Invalid online_offset/online_value"));
            }
            p.onlineOffset = off;
            p.onlineValue = static_cast<uint8_t>(val);
        }

        if (obj.contains(QStringLiteral("charging_offset")) && obj.value(QStringLiteral("charging_offset")).isDouble()) {
            const int off = obj.value(QStringLiteral("charging_offset")).toInt(-1);
            if (off < 0) {
                return fail(QStringLiteral("Invalid charging_offset"));
            }
            p.chargingOffset = off;
            const int mask = obj.value(QStringLiteral("charging_mask")).toInt(0xFF);
            p.chargingMask = static_cast<uint8_t>(std::clamp(mask, 1, 255));
        }

        if (obj.contains(QStringLiteral("voltage_be_offset")) && obj.value(QStringLiteral("voltage_be_offset")).isDouble()) {
            const int off = obj.value(QStringLiteral("voltage_be_offset")).toInt(-1);
            if (off < 0) {
                return fail(QStringLiteral("Invalid voltage_be_offset"));
            }
            p.voltageBeOffset = off;
        }
        if (obj.contains(QStringLiteral("voltage_le_offset")) && obj.value(QStringLiteral("voltage_le_offset")).isDouble()) {
            const int off = obj.value(QStringLiteral("voltage_le_offset")).toInt(-1);
            if (off < 0) {
                return fail(QStringLiteral("Invalid voltage_le_offset"));
            }
            p.voltageLeOffset = off;
        }
    }

    return p;
}

bool ProfileRegistry::loadFromDirectories(const QStringList &dirs) {
    m_profiles.clear();
    for (const QString &dirPath : dirs) {
        QDir dir(dirPath);
        if (!dir.exists()) {
            continue;
        }
        const QStringList files = dir.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name);
        for (const QString &fileName : files) {
            QFile f(dir.filePath(fileName));
            if (!f.open(QIODevice::ReadOnly)) {
                qWarning("ProfileRegistry: cannot open %s", qPrintable(f.fileName()));
                continue;
            }
            QString err;
            auto parsed = parseProfileJson(f.readAll(), &err);
            if (!parsed.has_value()) {
                qWarning("ProfileRegistry: skipping %s (%s)", qPrintable(f.fileName()), qPrintable(err));
                continue;
            }
            m_profiles.insert(parsed->id, *parsed);
        }
    }
    return !m_profiles.isEmpty();
}

QList<DeviceProfile> ProfileRegistry::allProfiles() const {
    return m_profiles.values();
}

QList<DeviceProfile> ProfileRegistry::profilesByProtocol(const QString &protocol) const {
    QList<DeviceProfile> result;
    for (const auto &p : m_profiles) {
        if (p.protocol == protocol) {
            result.append(p);
        }
    }
    return result;
}

std::optional<DeviceProfile> ProfileRegistry::findById(const QString &id) const {
    auto it = m_profiles.constFind(id);
    if (it == m_profiles.constEnd()) {
        return std::nullopt;
    }
    return it.value();
}

QString ProfileRegistry::userProfilesDir() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
           + QStringLiteral("/battery-widget/profiles");
}

} // namespace bw
