#include "core/I18n.h"

namespace bw {

I18n::I18n(QObject *parent) : QObject(parent) {}

I18n &I18n::instance() {
    static I18n inst;
    return inst;
}

Language I18n::language() const {
    return static_cast<Language>(m_lang.load(std::memory_order_relaxed));
}

QString I18n::languageCode() const {
    return isUkrainian() ? QStringLiteral("uk") : QStringLiteral("en");
}

bool I18n::isUkrainian() const {
    return m_lang.load(std::memory_order_relaxed) == static_cast<int>(Language::Ukrainian);
}

QString I18n::normalizeLanguageCode(const QString &code) {
    const QString low = code.trimmed().toLower();
    if (low == QLatin1String("uk") || low == QLatin1String("ua") ||
        low.startsWith(QLatin1String("uk_")) || low.startsWith(QLatin1String("uk-"))) {
        return QStringLiteral("uk");
    }
    return QStringLiteral("en");
}

void I18n::setLanguage(Language lang) {
    const int next = static_cast<int>(lang);
    const int prev = m_lang.exchange(next, std::memory_order_relaxed);
    if (prev != next) {
        emit languageChanged(lang);
    }
}

void I18n::setLanguageCode(const QString &code) {
    setLanguage(normalizeLanguageCode(code) == QLatin1String("uk")
                    ? Language::Ukrainian
                    : Language::English);
}

QString trDevicesCount(int count) {
    if (!I18n::instance().isUkrainian()) {
        return count == 1
                   ? QStringLiteral("1 device")
                   : QStringLiteral("%1 devices").arg(count);
    }
    const int absCount = count < 0 ? -count : count;
    const int mod10 = absCount % 10;
    const int mod100 = absCount % 100;
    if (mod10 == 1 && mod100 != 11) {
        return QStringLiteral("%1 пристрій").arg(count);
    }
    if (mod10 >= 2 && mod10 <= 4 && (mod100 < 12 || mod100 > 14)) {
        return QStringLiteral("%1 пристрої").arg(count);
    }
    return QStringLiteral("%1 пристроїв").arg(count);
}

} // namespace bw
