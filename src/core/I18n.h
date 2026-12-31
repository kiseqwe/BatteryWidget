#pragma once

#include <QObject>
#include <QString>
#include <atomic>

namespace bw {

enum class Language : int {
    English = 0,
    Ukrainian = 1,
};

class I18n : public QObject {
    Q_OBJECT

public:
    static I18n &instance();

    Language language() const;
    QString languageCode() const;
    bool isUkrainian() const;

    void setLanguage(Language lang);
    void setLanguageCode(const QString &code);

    static QString normalizeLanguageCode(const QString &code);

signals:
    void languageChanged(bw::Language lang);

private:
    explicit I18n(QObject *parent = nullptr);
    std::atomic<int> m_lang{static_cast<int>(Language::English)};
};

inline QString trText(const char *en, const char *uk) {
    return QString::fromUtf8(I18n::instance().isUkrainian() ? uk : en);
}

QString trDevicesCount(int count);

} // namespace bw
