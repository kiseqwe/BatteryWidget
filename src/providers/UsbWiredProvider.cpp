#include "providers/UsbWiredProvider.h"

#include "core/I18n.h"

#include <QDir>
#include <QFile>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QTextStream>
#include <algorithm>

#ifdef Q_OS_WIN
#include <windows.h>
#include <setupapi.h>
#include <devpropdef.h>
extern "C" {
#include <hidsdi.h>
}
#include <vector>
#endif

namespace bw {

namespace {

QString readTrimmedFile(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromUtf8(f.readAll()).trimmed();
}

bool parseHex16(const QString &raw, uint16_t &out) {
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

bool parseHidIdLine(const QString &val, uint16_t &busOut, uint16_t &vidOut, uint16_t &pidOut) {
    // Format: BBBB:VVVVVVVV:PPPPPPPP
    const QStringList parts = val.trimmed().split(QLatin1Char(':'));
    if (parts.size() != 3) {
        return false;
    }
    bool okBus = false, okVid = false, okPid = false;
    const uint bus = parts[0].toUInt(&okBus, 16);
    const uint vid = parts[1].toUInt(&okVid, 16);
    const uint pid = parts[2].toUInt(&okPid, 16);
    if (!okBus || !okVid || !okPid || bus > 0xFFFF || vid > 0xFFFF || pid > 0xFFFF) {
        return false;
    }
    busOut = static_cast<uint16_t>(bus);
    vidOut = static_cast<uint16_t>(vid);
    pidOut = static_cast<uint16_t>(pid);
    return true;
}

struct KnownWiredPreset {
    uint16_t vid;
    uint16_t pid;
    const char *name;
    IconType icon;
    const char *hubUrl;
};

const KnownWiredPreset *findKnownPreset(uint16_t vid, uint16_t pid) {
    static const KnownWiredPreset kPresets[] = {
        {0x19f5, 0xfe24, "Magger 68HE", IconType::Keyboard, "https://luminkey.club/"},
        {0x3554, 0xf505, "VGN Dragonfly", IconType::Mouse, "https://hub.atk.pro/"},
        {0x3554, 0xf506, "VGN Dragonfly", IconType::Mouse, "https://hub.atk.pro/"},
    };
    for (const auto &p : kPresets) {
        if (p.vid == vid && p.pid == pid) {
            return &p;
        }
    }
    return nullptr;
}

IconType inferHardwareIcon(uint16_t vid,
                           const QString &nameLower,
                           bool hasKeyboardProto,
                           bool hasMouseProto,
                           bool hasAudioClass,
                           bool hasVideoClass) {
    // Explicit vendor IDs for dedicated audio / mic / keyboard brands
    if (vid == 0x352F) { // Maono microphones & audio interfaces
        return IconType::Microphone;
    }
    if (vid == 0x2972 || vid == 0x3302) { // FiiO, Moondrop USB DACs & DSP IEMs
        return IconType::Headphones;
    }
    if (vid == 0x291D) { // MCHOSE V9 / V9 Pro / S9 Pro / G9 Pro wireless headsets
        return IconType::Headphones;
    }
    if (vid == 0x5253 || vid == 0x2023) { // MCHOSE classic / A5 Gen-1 wireless mice
        return IconType::Mouse;
    }
    if (vid == 0x388D || (vid == 0x41E4 && !nameLower.contains(QLatin1String("a5")) &&
                          !nameLower.contains(QLatin1String("v9")) &&
                          !nameLower.contains(QLatin1String("s9")) &&
                          !nameLower.contains(QLatin1String("g9")))) { // Lofree & MCHOSE keyboards
        return IconType::Keyboard;
    }

    // MCHOSE headsets (must be checked before brand-level "mchose" mouse match below)
    if (nameLower.contains(QLatin1String("mchose")) &&
        (hasAudioClass ||
         nameLower.contains(QLatin1String("headset")) ||
         nameLower.contains(QLatin1String("v9")) ||
         nameLower.contains(QLatin1String("s9")) ||
         nameLower.contains(QLatin1String("g9")) ||
         nameLower.contains(QLatin1String("x9")) ||
         nameLower.contains(QLatin1String("k9")) ||
         nameLower.contains(QLatin1String("r9")) ||
         nameLower.contains(QLatin1String("k20")) ||
         nameLower.contains(QLatin1String("g20")))) {
        return IconType::Headphones;
    }

    // MCHOSE keyboards (must be checked before brand-level "mchose" mouse match below)
    if (nameLower.contains(QLatin1String("mchose")) &&
        (nameLower.contains(QLatin1String("keyboard")) ||
         nameLower.contains(QLatin1String("keyb")) ||
         nameLower.contains(QLatin1String("x75")) ||
         nameLower.contains(QLatin1String("g75")) ||
         nameLower.contains(QLatin1String("g87")) ||
         nameLower.contains(QLatin1String("g98")) ||
         nameLower.contains(QLatin1String("gx87")) ||
         nameLower.contains(QLatin1String("k87")) ||
         nameLower.contains(QLatin1String("k99")) ||
         nameLower.contains(QLatin1String("kx75")) ||
         nameLower.contains(QLatin1String("z75")) ||
         nameLower.contains(QLatin1String("ut98")) ||
         nameLower.contains(QLatin1String("mix 87")) ||
         nameLower.contains(QLatin1String("mix87")) ||
         nameLower.contains(QLatin1String("ace 60")) ||
         nameLower.contains(QLatin1String("ace 68")) ||
         nameLower.contains(QLatin1String("ace 75")) ||
         nameLower.contains(QLatin1String("ace60")) ||
         nameLower.contains(QLatin1String("ace68")) ||
         nameLower.contains(QLatin1String("ace75")) ||
         nameLower.contains(QLatin1String("jet 75")) ||
         nameLower.contains(QLatin1String("jet75")) ||
         nameLower.contains(QLatin1String("gt 75")) ||
         nameLower.contains(QLatin1String("gt75")) ||
         nameLower.contains(QLatin1String("god 60")) ||
         nameLower.contains(QLatin1String("god60")) ||
         nameLower.contains(QLatin1String("zero75")) ||
         nameLower.contains(QLatin1String("bh65")) ||
         (hasKeyboardProto && !hasMouseProto))) {
        return IconType::Keyboard;
    }

    // Mice (check specific mouse models before brand-level keyboard matches like Keychron/Lemokey/Ajazz)
    if (nameLower.contains(QLatin1String("mouse")) ||
        nameLower.contains(QLatin1String("viper")) ||
        nameLower.contains(QLatin1String("superlight")) ||
        nameLower.contains(QLatin1String("dragonfly")) ||
        nameLower.contains(QLatin1String("deathadder")) ||
        nameLower.contains(QLatin1String("basilisk")) ||
        nameLower.contains(QLatin1String("orochi")) ||
        nameLower.contains(QLatin1String("naga")) ||
        nameLower.contains(QLatin1String("g pro")) ||
        nameLower.contains(QLatin1String("g305")) ||
        nameLower.contains(QLatin1String("g502")) ||
        nameLower.contains(QLatin1String("g703")) ||
        nameLower.contains(QLatin1String("g903")) ||
        nameLower.contains(QLatin1String("mx master")) ||
        nameLower.contains(QLatin1String("mx anywhere")) ||
        nameLower.contains(QLatin1String("mx vertical")) ||
        nameLower.contains(QLatin1String("lamzu")) ||
        nameLower.contains(QLatin1String("pulsar")) ||
        nameLower.contains(QLatin1String("vxe")) ||
        nameLower.contains(QLatin1String("atk ")) ||
        nameLower.contains(QLatin1String("aerox")) ||
        nameLower.contains(QLatin1String("zowie")) ||
        nameLower.contains(QLatin1String("scyrox")) ||
        nameLower.contains(QLatin1String("wlmouse")) ||
        nameLower.contains(QLatin1String("finalmouse")) ||
        nameLower.contains(QLatin1String("mchose")) ||
        nameLower.contains(QLatin1String("zaopin")) ||
        nameLower.contains(QLatin1String("incott")) ||
        nameLower.contains(QLatin1String("ghero")) ||
        nameLower.contains(QLatin1String("attack shark")) ||
        nameLower.contains(QLatin1String("attackshark")) ||
        nameLower.contains(QLatin1String("aj199")) ||
        nameLower.contains(QLatin1String("aj139")) ||
        nameLower.contains(QLatin1String("aj159")) ||
        nameLower.contains(QLatin1String("aj179")) ||
        nameLower.contains(QLatin1String("delux")) ||
        nameLower.contains(QLatin1String("kysona")) ||
        nameLower.contains(QLatin1String("phylina")) ||
        nameLower.contains(QLatin1String("inphic")) ||
        nameLower.contains(QLatin1String("darmoshark")) ||
        nameLower.contains(QLatin1String("rawm")) ||
        nameLower.contains(QLatin1String("waizowl")) ||
        nameLower.contains(QLatin1String("xm2")) ||
        nameLower.contains(QLatin1String("op1"))) {
        return IconType::Mouse;
    }

    // Keyboards (custom, mechanical, Hall-Effect / magnetic)
    if (nameLower.contains(QLatin1String("keyboard")) ||
        nameLower.contains(QLatin1String("keyb")) ||
        nameLower.contains(QLatin1String("magger")) ||
        nameLower.contains(QLatin1String("wooting")) ||
        nameLower.contains(QLatin1String("keychron")) ||
        nameLower.contains(QLatin1String("lemokey")) ||
        nameLower.contains(QLatin1String("akko")) ||
        nameLower.contains(QLatin1String("monsgeek")) ||
        nameLower.contains(QLatin1String("aula")) ||
        nameLower.contains(QLatin1String("royal kludge")) ||
        nameLower.contains(QLatin1String("rkm75")) ||
        nameLower.contains(QLatin1String("rk61")) ||
        nameLower.contains(QLatin1String("rk84")) ||
        nameLower.contains(QLatin1String("epomaker")) ||
        nameLower.contains(QLatin1String("cidoo")) ||
        nameLower.contains(QLatin1String("xinmeng")) ||
        nameLower.contains(QLatin1String("leobog")) ||
        nameLower.contains(QLatin1String("kbdfans")) ||
        nameLower.contains(QLatin1String("tofu65")) ||
        nameLower.contains(QLatin1String("qwertykeys")) ||
        nameLower.contains(QLatin1String("qk65")) ||
        nameLower.contains(QLatin1String("qk75")) ||
        nameLower.contains(QLatin1String("qk80")) ||
        nameLower.contains(QLatin1String("qk100")) ||
        nameLower.contains(QLatin1String("neo65")) ||
        nameLower.contains(QLatin1String("neo70")) ||
        nameLower.contains(QLatin1String("neo80")) ||
        nameLower.contains(QLatin1String("wuque")) ||
        nameLower.contains(QLatin1String("meletrix")) ||
        nameLower.contains(QLatin1String("zoom65")) ||
        nameLower.contains(QLatin1String("zoom75")) ||
        nameLower.contains(QLatin1String("owlab")) ||
        nameLower.contains(QLatin1String("graystudio")) ||
        nameLower.contains(QLatin1String("space65")) ||
        nameLower.contains(QLatin1String("space80")) ||
        nameLower.contains(QLatin1String("angry miao")) ||
        nameLower.contains(QLatin1String("cyberboard")) ||
        nameLower.contains(QLatin1String("melgeek")) ||
        nameLower.contains(QLatin1String("made68")) ||
        nameLower.contains(QLatin1String("made84")) ||
        nameLower.contains(QLatin1String("lofree")) ||
        nameLower.contains(QLatin1String("drunkdeer")) ||
        nameLower.contains(QLatin1String("everglide")) ||
        nameLower.contains(QLatin1String("irok")) ||
        nameLower.contains(QLatin1String("madlions")) ||
        nameLower.contains(QLatin1String("mad60")) ||
        nameLower.contains(QLatin1String("mad68")) ||
        nameLower.contains(QLatin1String("nano68")) ||
        nameLower.contains(QLatin1String("luminkey")) ||
        nameLower.contains(QLatin1String("kbd")) ||
        nameLower.contains(QLatin1String("68he")) ||
        nameLower.contains(QLatin1String("60he"))) {
        return IconType::Keyboard;
    }

    if (hasVideoClass ||
        nameLower.contains(QLatin1String("webcam")) ||
        nameLower.contains(QLatin1String("camera")) ||
        nameLower.contains(QLatin1String("facecam")) ||
        nameLower.contains(QLatin1String("brio")) ||
        nameLower.contains(QLatin1String("kiyo"))) {
        return IconType::Webcam;
    }

    // Microphones
    if (nameLower.contains(QLatin1String("microphone")) ||
        nameLower.contains(QLatin1String("quadcast")) ||
        nameLower.contains(QLatin1String("solocast")) ||
        nameLower.contains(QLatin1String("fifine")) ||
        nameLower.contains(QLatin1String("maono")) ||
        nameLower.contains(QLatin1String("boya")) ||
        nameLower.contains(QLatin1String("comica")) ||
        nameLower.contains(QLatin1String("yeti")) ||
        nameLower.contains(QLatin1String("podmic")) ||
        nameLower.contains(QLatin1String("at2020")) ||
        nameLower.contains(QLatin1String("shure")) ||
        nameLower.contains(QLatin1String("rode")) ||
        nameLower.contains(QLatin1String("wave:")) ||
        nameLower.contains(QLatin1String(" mic")) ||
        nameLower.endsWith(QLatin1String("mic"))) {
        return IconType::Microphone;
    }

    // Headphones, IEMs & USB DACs / DSP cables
    if (nameLower.contains(QLatin1String("headset")) ||
        nameLower.contains(QLatin1String("headphone")) ||
        nameLower.contains(QLatin1String("earbud")) ||
        nameLower.contains(QLatin1String("moondrop")) ||
        nameLower.contains(QLatin1String("freedsp")) ||
        nameLower.contains(QLatin1String("truthear")) ||
        nameLower.contains(QLatin1String("7hz")) ||
        nameLower.contains(QLatin1String("simgot")) ||
        nameLower.contains(QLatin1String("dew4x")) ||
        nameLower.contains(QLatin1String("kiwi ears")) ||
        nameLower.contains(QLatin1String("tangzu")) ||
        nameLower.contains(QLatin1String("fiio")) ||
        nameLower.contains(QLatin1String("jadeaudio")) ||
        nameLower.contains(QLatin1String("dunu")) ||
        nameLower.contains(QLatin1String("aful")) ||
        nameLower.contains(QLatin1String("snowynight")) ||
        nameLower.contains(QLatin1String("kz ")) ||
        nameLower.contains(QLatin1String("cca ")) ||
        nameLower.contains(QLatin1String("audio")) ||
        nameLower.contains(QLatin1String("dac"))) {
        return IconType::Headphones;
    }

    if (nameLower.contains(QLatin1String("gamepad")) ||
        nameLower.contains(QLatin1String("controller")) ||
        nameLower.contains(QLatin1String("dualsense")) ||
        nameLower.contains(QLatin1String("xbox"))) {
        return IconType::Gamepad;
    }
    if (hasMouseProto) {
        return IconType::Mouse;
    }
    if (hasKeyboardProto) {
        return IconType::Keyboard;
    }
    if (hasAudioClass) {
        return IconType::Headphones;
    }
    return IconType::Generic;
}

QString guessWiredHubUrl(uint16_t vid, const QString &nameLower) {
    // Keyboards
    if (vid == 0x362D || nameLower.contains(QLatin1String("lemokey"))) {
        return QStringLiteral("https://launcher.lemokey.com/");
    }
    if (vid == 0x3434 || nameLower.contains(QLatin1String("keychron"))) {
        return QStringLiteral("https://launcher.keychron.com/");
    }
    if (nameLower.contains(QLatin1String("monsgeek"))) {
        return QStringLiteral("https://app.monsgeek.com/");
    }
    if (nameLower.contains(QLatin1String("akko"))) {
        return QStringLiteral("https://en.akkogear.com/download/");
    }
    if (nameLower.contains(QLatin1String("aula"))) {
        return QStringLiteral("https://www.aulastar.com/");
    }
    if (nameLower.contains(QLatin1String("royal kludge")) || nameLower.contains(QLatin1String("rkm75")) ||
        nameLower.contains(QLatin1String("rk61")) || nameLower.contains(QLatin1String("rk84"))) {
        return QStringLiteral("https://rkgamingstore.com/");
    }
    if (nameLower.contains(QLatin1String("epomaker"))) {
        return QStringLiteral("https://epomaker.com/");
    }
    if (nameLower.contains(QLatin1String("cidoo"))) {
        return QStringLiteral("https://cidootech.com/pages/downloads");
    }
    if (nameLower.contains(QLatin1String("leobog"))) {
        return QStringLiteral("https://leobogtech.com/");
    }
    if (nameLower.contains(QLatin1String("angry miao")) || nameLower.contains(QLatin1String("cyberboard"))) {
        return QStringLiteral("https://ammaster.angrymiao.com/");
    }
    if (nameLower.contains(QLatin1String("melgeek")) || nameLower.contains(QLatin1String("made68")) ||
        nameLower.contains(QLatin1String("made84"))) {
        return QStringLiteral("https://melody.melgeek.com/");
    }
    if (vid == 0x388D || nameLower.contains(QLatin1String("lofree"))) {
        return QStringLiteral("https://www.lofree.co/pages/download");
    }
    if (nameLower.contains(QLatin1String("drunkdeer"))) {
        return QStringLiteral("https://web.drunkdeer.com/");
    }
    if (nameLower.contains(QLatin1String("everglide"))) {
        return QStringLiteral("https://keebforce.com/");
    }
    if (nameLower.contains(QLatin1String("irok"))) {
        return QStringLiteral("https://driver.irok.cc/");
    }
    if (nameLower.contains(QLatin1String("madlions")) || nameLower.contains(QLatin1String("mad60")) ||
        nameLower.contains(QLatin1String("mad68")) || nameLower.contains(QLatin1String("nano68"))) {
        return QStringLiteral("https://hub.fgg.com.cn/");
    }
    if (nameLower.contains(QLatin1String("kbdfans")) || nameLower.contains(QLatin1String("tofu65")) ||
        nameLower.contains(QLatin1String("qwertykeys")) || nameLower.contains(QLatin1String("qk65")) ||
        nameLower.contains(QLatin1String("qk75")) || nameLower.contains(QLatin1String("qk80")) ||
        nameLower.contains(QLatin1String("qk100")) || nameLower.contains(QLatin1String("neo65")) ||
        nameLower.contains(QLatin1String("neo70")) || nameLower.contains(QLatin1String("neo80")) ||
        nameLower.contains(QLatin1String("wuque")) || nameLower.contains(QLatin1String("meletrix")) ||
        nameLower.contains(QLatin1String("zoom65")) || nameLower.contains(QLatin1String("zoom75")) ||
        nameLower.contains(QLatin1String("owlab")) || nameLower.contains(QLatin1String("graystudio")) ||
        nameLower.contains(QLatin1String("space65")) || nameLower.contains(QLatin1String("space80")) ||
        nameLower.contains(QLatin1String("xinmeng"))) {
        return QStringLiteral("https://usevia.app/");
    }

    // Mice
    if (vid == 0x373B || nameLower.contains(QLatin1String("atk ")) || nameLower.contains(QLatin1String("vxe")) ||
        nameLower.contains(QLatin1String("vgn")) || nameLower.contains(QLatin1String("dragonfly"))) {
        return QStringLiteral("https://hub.atk.pro/");
    }
    if (nameLower.contains(QLatin1String("attack shark")) || nameLower.contains(QLatin1String("attackshark"))) {
        return QStringLiteral("https://attackshark.com/");
    }
    if (vid == 0x0300 || nameLower.contains(QLatin1String("ajazz")) || nameLower.contains(QLatin1String("aj199")) ||
        nameLower.contains(QLatin1String("aj139")) || nameLower.contains(QLatin1String("aj159")) ||
        nameLower.contains(QLatin1String("aj179"))) {
        return QStringLiteral("https://ajazz.gearfusion.com/");
    }
    if (nameLower.contains(QLatin1String("delux"))) {
        return QStringLiteral("https://www.deluxworld.com/");
    }
    if (nameLower.contains(QLatin1String("kysona"))) {
        return QStringLiteral("https://shop.kysona.com/");
    }
    if (vid == 0x3837 || vid == 0x41E4 || vid == 0x5253 || vid == 0x2023 || vid == 0x291D ||
        nameLower.contains(QLatin1String("mchose"))) {
        return QStringLiteral("https://www.mchose.com.cn/");
    }
    if (vid == 0x260D || nameLower.contains(QLatin1String("darmoshark"))) {
        return QStringLiteral("https://darmoshark.com/");
    }
    if (nameLower.contains(QLatin1String("incott")) || nameLower.contains(QLatin1String("ghero"))) {
        return QStringLiteral("https://incottwebdriver.netlify.app/");
    }
    if (nameLower.contains(QLatin1String("rawm"))) {
        return QStringLiteral("https://www.rawmshop.com/");
    }
    if (nameLower.contains(QLatin1String("waizowl"))) {
        return QStringLiteral("https://waizowl.com/");
    }
    if (nameLower.contains(QLatin1String("zaopin"))) {
        return QStringLiteral("https://www.controlhub.top/zaopin/");
    }
    if (nameLower.contains(QLatin1String("scyrox"))) {
        return QStringLiteral("https://scyrox.net/");
    }
    if (vid == 0x373E || vid == 0x37B0 || nameLower.contains(QLatin1String("lamzu"))) {
        return QStringLiteral("https://www.lamzu.net/");
    }
    if (vid == 0x36A7 || nameLower.contains(QLatin1String("wlmouse")) || nameLower.contains(QLatin1String("beast x"))) {
        return QStringLiteral("https://hub.wlmouse.com/");
    }
    if (nameLower.contains(QLatin1String("pulsar"))) {
        return QStringLiteral("https://bbb.pulsar.gg/");
    }

    // USB DACs & DSP IEMs with WebHID PEQ configurators
    if (vid == 0x2972 || nameLower.contains(QLatin1String("fiio")) || nameLower.contains(QLatin1String("jadeaudio"))) {
        return QStringLiteral("https://fiiocontrol.fiio.com/");
    }
    if (vid == 0x3302 || nameLower.contains(QLatin1String("moondrop")) || nameLower.contains(QLatin1String("freedsp"))) {
        return QStringLiteral("https://hub.moondroplab.tech/");
    }

    return {};
}

bool isRecognizedUsbAudioPeripheral(uint16_t vid, const QString &nameLower) {
    if (vid == 0x2972 || vid == 0x3302 || vid == 0x352F) {
        return true;
    }
    return nameLower.contains(QLatin1String("fifine")) ||
           nameLower.contains(QLatin1String("maono")) ||
           nameLower.contains(QLatin1String("boya")) ||
           nameLower.contains(QLatin1String("comica")) ||
           nameLower.contains(QLatin1String("quadcast")) ||
           nameLower.contains(QLatin1String("solocast")) ||
           nameLower.contains(QLatin1String("moondrop")) ||
           nameLower.contains(QLatin1String("freedsp")) ||
           nameLower.contains(QLatin1String("truthear")) ||
           nameLower.contains(QLatin1String("7hz")) ||
           nameLower.contains(QLatin1String("simgot")) ||
           nameLower.contains(QLatin1String("dew4x")) ||
           nameLower.contains(QLatin1String("kiwi ears")) ||
           nameLower.contains(QLatin1String("tangzu")) ||
           nameLower.contains(QLatin1String("fiio")) ||
           nameLower.contains(QLatin1String("jadeaudio")) ||
           nameLower.contains(QLatin1String("dunu")) ||
           nameLower.contains(QLatin1String("aful")) ||
           nameLower.contains(QLatin1String("snowynight"));
}

QString interfaceClassLabel(const QString &ifaceClass) {
    if (ifaceClass == QLatin1String("01")) return QStringLiteral("Audio");
    if (ifaceClass == QLatin1String("03")) return QStringLiteral("HID");
    if (ifaceClass == QLatin1String("08")) return QStringLiteral("Storage");
    if (ifaceClass == QLatin1String("0e")) return QStringLiteral("Video");
    if (ifaceClass == QLatin1String("e0")) return QStringLiteral("Wireless");
    if (ifaceClass == QLatin1String("ff")) return QStringLiteral("Vendor");
    return {};
}

} // namespace

UsbWiredProvider::UsbWiredProvider(const ProfileRegistry &registry,
                                   QString sysfsUsbRoot,
                                   QString sysfsHidrawRoot,
                                   QString usbIdsPath)
    : m_registry(registry),
      m_sysfsUsbRoot(std::move(sysfsUsbRoot)),
      m_sysfsHidrawRoot(std::move(sysfsHidrawRoot)),
      m_usbIdsPath(std::move(usbIdsPath)) {}

bool UsbWiredProvider::parseVidPid(const QString &sourceId, uint16_t &vidOut, uint16_t &pidOut) {
    const QStringList parts = sourceId.trimmed().split(QLatin1Char(':'));
    if (parts.size() != 2) {
        return false;
    }
    return parseHex16(parts[0], vidOut) && parseHex16(parts[1], pidOut);
}

QString UsbWiredProvider::formatVidPid(uint16_t vid, uint16_t pid) {
    return QStringLiteral("%1:%2")
        .arg(vid, 4, 16, QLatin1Char('0'))
        .arg(pid, 4, 16, QLatin1Char('0'));
}

bool UsbWiredProvider::parseWindowsDeviceInstanceVidPid(const QString &instanceId,
                                                        uint16_t &vidOut,
                                                        uint16_t &pidOut,
                                                        bool *isBluetoothOut) {
    const QString upper = instanceId.trimmed().toUpper();
    if (isBluetoothOut) {
        *isBluetoothOut = upper.startsWith(QLatin1String("BTHENUM\\")) ||
                          upper.startsWith(QLatin1String("BTHLE\\")) ||
                          upper.startsWith(QLatin1String("BTHLEDEVICE\\")) ||
                          upper.contains(QLatin1String("00001812-0000-1000-8000-00805F9B34FB"));
    }

    // Standard USB / USB-HID format: VID_XXXX&PID_YYYY
    static const QRegularExpression reUsb(QStringLiteral(R"(VID_([0-9A-F]{4})&PID_([0-9A-F]{4}))"));
    if (const auto m = reUsb.match(upper); m.hasMatch()) {
        uint16_t v = 0, p = 0;
        if (parseHex16(m.captured(1), v) && parseHex16(m.captured(2), p)) {
            vidOut = v;
            pidOut = p;
            return true;
        }
    }

    // Bluetooth HID / GATT format: VID&02046D_PID&B034 or VID&0002054C_PID&0CE6
    static const QRegularExpression reBt(QStringLiteral(R"(VID&[0-9A-F]{0,4}([0-9A-F]{4})_PID&([0-9A-F]{4}))"));
    if (const auto m = reBt.match(upper); m.hasMatch()) {
        uint16_t v = 0, p = 0;
        if (parseHex16(m.captured(1), v) && parseHex16(m.captured(2), p)) {
            vidOut = v;
            pidOut = p;
            if (isBluetoothOut) {
                *isBluetoothOut = true;
            }
            return true;
        }
    }

    return false;
}

bool UsbWiredProvider::isClaimedByProfile(uint16_t vid, uint16_t pid) const {
    for (const DeviceProfile &profile : m_registry.allProfiles()) {
        for (const HidMatchRule &rule : profile.match) {
            if (rule.vendorId == vid && rule.productIds.contains(pid)) {
                return true;
            }
        }
    }
    return false;
}

bool UsbWiredProvider::isUsbDevicePresent(uint16_t vid, uint16_t pid) const {
    QDir root(m_sysfsUsbRoot);
#ifdef Q_OS_WIN
    if (!root.exists()) {
        HDEVINFO devInfo = SetupDiGetClassDevsW(nullptr, L"USB", nullptr,
                                                DIGCF_ALLCLASSES | DIGCF_PRESENT);
        if (devInfo == INVALID_HANDLE_VALUE) {
            return false;
        }
        bool found = false;
        SP_DEVINFO_DATA devData{};
        devData.cbSize = sizeof(devData);
        for (DWORD i = 0; SetupDiEnumDeviceInfo(devInfo, i, &devData); ++i) {
            wchar_t instId[512]{};
            if (!SetupDiGetDeviceInstanceIdW(devInfo, &devData, instId, 512, nullptr)) {
                continue;
            }
            uint16_t dVid = 0, dPid = 0;
            if (parseWindowsDeviceInstanceVidPid(QString::fromWCharArray(instId), dVid, dPid) &&
                dVid == vid && dPid == pid) {
                found = true;
                break;
            }
        }
        SetupDiDestroyDeviceInfoList(devInfo);
        return found;
    }
#endif
    if (!root.exists()) {
        return false;
    }
    const QStringList entries = root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &entry : entries) {
        if (entry.contains(QLatin1Char(':'))) {
            continue;
        }
        const QString devDir = root.filePath(entry);
        uint16_t dVid = 0;
        uint16_t dPid = 0;
        if (parseHex16(readTrimmedFile(devDir + QStringLiteral("/idVendor")), dVid) &&
            parseHex16(readTrimmedFile(devDir + QStringLiteral("/idProduct")), dPid)) {
            if (dVid == vid && dPid == pid) {
                return true;
            }
        }
    }
    return false;
}

bool UsbWiredProvider::isHidDevicePresent(uint16_t vid, uint16_t pid) const {
    QDir root(m_sysfsHidrawRoot);
#ifdef Q_OS_WIN
    if (!root.exists()) {
        HDEVINFO devInfo = SetupDiGetClassDevsW(nullptr, L"HID", nullptr,
                                                DIGCF_ALLCLASSES | DIGCF_PRESENT);
        if (devInfo == INVALID_HANDLE_VALUE) {
            return false;
        }
        bool found = false;
        SP_DEVINFO_DATA devData{};
        devData.cbSize = sizeof(devData);
        for (DWORD i = 0; SetupDiEnumDeviceInfo(devInfo, i, &devData); ++i) {
            wchar_t instId[512]{};
            if (!SetupDiGetDeviceInstanceIdW(devInfo, &devData, instId, 512, nullptr)) {
                continue;
            }
            uint16_t dVid = 0, dPid = 0;
            if (parseWindowsDeviceInstanceVidPid(QString::fromWCharArray(instId), dVid, dPid) &&
                dVid == vid && dPid == pid) {
                found = true;
                break;
            }
        }
        SetupDiDestroyDeviceInfoList(devInfo);
        return found;
    }
#endif
    if (!root.exists()) {
        return false;
    }
    const QStringList entries = root.entryList({QStringLiteral("hidraw*")},
                                               QDir::Dirs | QDir::NoDotAndDotDot,
                                               QDir::Name);
    for (const QString &entry : entries) {
        const QString uevent = readTrimmedFile(root.filePath(entry) + QStringLiteral("/device/uevent"));
        for (const QString &line : uevent.split(QLatin1Char('\n'))) {
            if (line.startsWith(QLatin1String("HID_ID="))) {
                uint16_t bus = 0, dVid = 0, dPid = 0;
                if (parseHidIdLine(line.mid(7), bus, dVid, dPid) && dVid == vid && dPid == pid) {
                    return true;
                }
            }
        }
    }
    return false;
}

QString UsbWiredProvider::lookupUsbIdsName(uint16_t vid, uint16_t pid) const {
    if (m_usbIdsPath.isEmpty()) {
        return {};
    }
    QFile f(m_usbIdsPath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }

    const QString targetVid = QStringLiteral("%1").arg(vid, 4, 16, QLatin1Char('0'));
    const QString targetPid = QStringLiteral("%1").arg(pid, 4, 16, QLatin1Char('0'));

    QString vendorName;
    bool inVendor = false;

    QTextStream ts(&f);
    while (!ts.atEnd()) {
        const QString line = ts.readLine();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) {
            continue;
        }
        // USB class section begins with "C " after device list
        if (line.startsWith(QLatin1String("C "))) {
            break;
        }
        if (!line.startsWith(QLatin1Char('\t'))) {
            if (inVendor) {
                break; // Passed target vendor block without matching PID
            }
            if (line.size() >= 6 &&
                line.left(4).compare(targetVid, Qt::CaseInsensitive) == 0 &&
                line[4] == QLatin1Char(' ')) {
                vendorName = line.mid(4).trimmed();
                inVendor = true;
            }
        } else if (inVendor && !line.startsWith(QLatin1String("\t\t"))) {
            const QString sub = line.mid(1);
            if (sub.size() >= 6 &&
                sub.left(4).compare(targetPid, Qt::CaseInsensitive) == 0 &&
                sub[4] == QLatin1Char(' ')) {
                const QString prodName = sub.mid(4).trimmed();
                if (!vendorName.isEmpty() &&
                    !prodName.startsWith(vendorName, Qt::CaseInsensitive)) {
                    return vendorName + QLatin1Char(' ') + prodName;
                }
                return prodName;
            }
        }
    }
    return vendorName;
}

QList<SystemHardwareDevice> UsbWiredProvider::enumerateAllUsbAndHid() const {
    struct EntryAccum {
        uint16_t vid = 0;
        uint16_t pid = 0;
        QString vidPid;
        QString manufacturer;
        QString product;
        QString hidName;
        QStringList hidNodes;
        QStringList ifaceLabels;
        bool hasUsb = false;
        bool hasHid = false;
        bool hasKeyboardProto = false;
        bool hasMouseProto = false;
        bool hasAudioClass = false;
        bool hasVideoClass = false;
        bool isBluetoothHid = false;
    };

    QMap<QString, EntryAccum> byVidPid;

    // 1. Scan all non-hub USB devices from /sys/bus/usb/devices
    QDir usbRoot(m_sysfsUsbRoot);
#ifdef Q_OS_WIN
    if (!usbRoot.exists() && !QDir(m_sysfsHidrawRoot).exists()) {
        constexpr DEVPROPKEY kPkeyBusReportedDesc = {
            {0x540B947E, 0x8B40, 0x45BC, {0xA8, 0xA2, 0x6A, 0x0B, 0x89, 0x4C, 0xBD, 0xA2}}, 4};

        auto readRegStr = [](HDEVINFO di, SP_DEVINFO_DATA *dd, DWORD prop) -> QString {
            DWORD regType = 0;
            DWORD req = 0;
            SetupDiGetDeviceRegistryPropertyW(di, dd, prop, &regType, nullptr, 0, &req);
            if (req < sizeof(wchar_t)) {
                return {};
            }
            std::vector<BYTE> buf(req, 0);
            if (!SetupDiGetDeviceRegistryPropertyW(di, dd, prop, &regType, buf.data(), req, nullptr)) {
                return {};
            }
            return QString::fromWCharArray(reinterpret_cast<const wchar_t *>(buf.data())).trimmed();
        };

        auto readBusReportedDesc = [&](HDEVINFO di, SP_DEVINFO_DATA *dd) -> QString {
            DEVPROPTYPE ptype = 0;
            DWORD req = 0;
            SetupDiGetDevicePropertyW(di, dd, &kPkeyBusReportedDesc, &ptype, nullptr, 0, &req, 0);
            if (req < sizeof(wchar_t) || ptype != DEVPROP_TYPE_STRING) {
                return {};
            }
            std::vector<BYTE> buf(req, 0);
            if (!SetupDiGetDevicePropertyW(di, dd, &kPkeyBusReportedDesc, &ptype, buf.data(), req, nullptr, 0)) {
                return {};
            }
            return QString::fromWCharArray(reinterpret_cast<const wchar_t *>(buf.data())).trimmed();
        };

        auto isGenericWinLabel = [](const QString &s) {
            const QString lo = s.trimmed().toLower();
            return lo.isEmpty() ||
                   lo == QLatin1String("usb input device") ||
                   lo == QLatin1String("usb composite device") ||
                   lo == QLatin1String("hid-compliant device") ||
                   lo == QLatin1String("hid-compliant vendor-defined device") ||
                   lo == QLatin1String("hid-compliant mouse") ||
                   lo == QLatin1String("hid-compliant system controller") ||
                   lo == QLatin1String("hid-compliant consumer control device") ||
                   lo == QLatin1String("hid keyboard device") ||
                   lo == QLatin1String("microsoft") ||
                   lo.startsWith(QLatin1String("(standard "));
        };

        // 1a. Enumerate present USB devices
        if (HDEVINFO usbInfo = SetupDiGetClassDevsW(nullptr, L"USB", nullptr,
                                                    DIGCF_ALLCLASSES | DIGCF_PRESENT);
            usbInfo != INVALID_HANDLE_VALUE) {
            SP_DEVINFO_DATA devData{};
            devData.cbSize = sizeof(devData);
            for (DWORD i = 0; SetupDiEnumDeviceInfo(usbInfo, i, &devData); ++i) {
                wchar_t instIdBuf[512]{};
                if (!SetupDiGetDeviceInstanceIdW(usbInfo, &devData, instIdBuf, 512, nullptr)) {
                    continue;
                }
                uint16_t vid = 0, pid = 0;
                if (!parseWindowsDeviceInstanceVidPid(QString::fromWCharArray(instIdBuf), vid, pid) ||
                    (vid == 0 && pid == 0)) {
                    continue;
                }

                const QString service = readRegStr(usbInfo, &devData, SPDRP_SERVICE).toLower();
                const QString desc = readRegStr(usbInfo, &devData, SPDRP_DEVICEDESC);
                const QString descLower = desc.toLower();
                if (service == QLatin1String("usbhub") || service == QLatin1String("usbhub3") ||
                    service == QLatin1String("usbxhci") || service == QLatin1String("usbehci") ||
                    service == QLatin1String("usbuhci") || service == QLatin1String("usbohci") ||
                    descLower.contains(QLatin1String("root hub")) ||
                    descLower.contains(QLatin1String("generic usb hub")) ||
                    descLower.contains(QLatin1String("superspeed usb hub"))) {
                    continue;
                }

                const QString vidPid = formatVidPid(vid, pid);
                EntryAccum &acc = byVidPid[vidPid];
                acc.vid = vid;
                acc.pid = pid;
                acc.vidPid = vidPid;
                acc.hasUsb = true;

                const QString busDesc = readBusReportedDesc(usbInfo, &devData);
                const QString friendly = readRegStr(usbInfo, &devData, SPDRP_FRIENDLYNAME);
                const QString mfg = readRegStr(usbInfo, &devData, SPDRP_MFG);
                const QString cls = readRegStr(usbInfo, &devData, SPDRP_CLASS).toLower();

                if (!isGenericWinLabel(mfg) && acc.manufacturer.isEmpty()) {
                    acc.manufacturer = mfg;
                }
                if (!isGenericWinLabel(busDesc) && acc.product.isEmpty()) {
                    acc.product = busDesc;
                } else if (!isGenericWinLabel(friendly) && acc.product.isEmpty()) {
                    acc.product = friendly;
                } else if (!isGenericWinLabel(desc) && acc.product.isEmpty()) {
                    acc.product = desc;
                }

                if (cls == QLatin1String("hidclass")) {
                    acc.hasHid = true;
                    if (!acc.ifaceLabels.contains(QStringLiteral("HID"))) {
                        acc.ifaceLabels.append(QStringLiteral("HID"));
                    }
                } else if (cls == QLatin1String("media") || cls == QLatin1String("audioendpoint")) {
                    acc.hasAudioClass = true;
                    if (!acc.ifaceLabels.contains(QStringLiteral("Audio"))) {
                        acc.ifaceLabels.append(QStringLiteral("Audio"));
                    }
                } else if (cls == QLatin1String("camera") || cls == QLatin1String("image")) {
                    acc.hasVideoClass = true;
                    if (!acc.ifaceLabels.contains(QStringLiteral("Video"))) {
                        acc.ifaceLabels.append(QStringLiteral("Video"));
                    }
                } else if (cls == QLatin1String("keyboard")) {
                    acc.hasHid = true;
                    acc.hasKeyboardProto = true;
                } else if (cls == QLatin1String("mouse")) {
                    acc.hasHid = true;
                    acc.hasMouseProto = true;
                }
            }
            SetupDiDestroyDeviceInfoList(usbInfo);
        }

        // 1b. Enumerate present HID devices (covers USB HID and Bluetooth HID)
        if (HDEVINFO hidInfo = SetupDiGetClassDevsW(nullptr, L"HID", nullptr,
                                                    DIGCF_ALLCLASSES | DIGCF_PRESENT);
            hidInfo != INVALID_HANDLE_VALUE) {
            SP_DEVINFO_DATA devData{};
            devData.cbSize = sizeof(devData);
            for (DWORD i = 0; SetupDiEnumDeviceInfo(hidInfo, i, &devData); ++i) {
                wchar_t instIdBuf[512]{};
                if (!SetupDiGetDeviceInstanceIdW(hidInfo, &devData, instIdBuf, 512, nullptr)) {
                    continue;
                }
                const QString instId = QString::fromWCharArray(instIdBuf);
                uint16_t vid = 0, pid = 0;
                bool isBt = false;
                if (!parseWindowsDeviceInstanceVidPid(instId, vid, pid, &isBt) ||
                    (vid == 0 && pid == 0)) {
                    continue;
                }

                const QString vidPid = formatVidPid(vid, pid);
                EntryAccum &acc = byVidPid[vidPid];
                acc.vid = vid;
                acc.pid = pid;
                acc.vidPid = vidPid;
                acc.hasHid = true;
                if (isBt) {
                    acc.isBluetoothHid = true;
                }

                const QString cls = readRegStr(hidInfo, &devData, SPDRP_CLASS).toLower();
                if (cls == QLatin1String("keyboard")) {
                    acc.hasKeyboardProto = true;
                } else if (cls == QLatin1String("mouse")) {
                    acc.hasMouseProto = true;
                }

                const QString busDesc = readBusReportedDesc(hidInfo, &devData);
                const QString friendly = readRegStr(hidInfo, &devData, SPDRP_FRIENDLYNAME);
                const QString desc = readRegStr(hidInfo, &devData, SPDRP_DEVICEDESC);
                if (!isGenericWinLabel(busDesc) && acc.hidName.isEmpty()) {
                    acc.hidName = busDesc;
                } else if (!isGenericWinLabel(friendly) && acc.hidName.isEmpty()) {
                    acc.hidName = friendly;
                } else if (!isGenericWinLabel(desc) && acc.hidName.isEmpty()) {
                    acc.hidName = desc;
                }
            }
            SetupDiDestroyDeviceInfoList(hidInfo);
        }

        // 1c. Enrich names & HID node labels via HidD_GetProductString
        GUID hidGuid{};
        HidD_GetHidGuid(&hidGuid);
        if (HDEVINFO ifInfo = SetupDiGetClassDevsW(&hidGuid, nullptr, nullptr,
                                                   DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
            ifInfo != INVALID_HANDLE_VALUE) {
            SP_DEVICE_INTERFACE_DATA ifData{};
            ifData.cbSize = sizeof(ifData);
            for (DWORD i = 0; SetupDiEnumDeviceInterfaces(ifInfo, nullptr, &hidGuid, i, &ifData); ++i) {
                DWORD req = 0;
                SetupDiGetDeviceInterfaceDetailW(ifInfo, &ifData, nullptr, 0, &req, nullptr);
                if (req == 0) {
                    continue;
                }
                std::vector<BYTE> detailBuf(req, 0);
                auto *detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W *>(detailBuf.data());
                detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
                if (!SetupDiGetDeviceInterfaceDetailW(ifInfo, &ifData, detail, req, nullptr, nullptr)) {
                    continue;
                }
                HANDLE h = CreateFileW(detail->DevicePath, 0,
                                       FILE_SHARE_READ | FILE_SHARE_WRITE,
                                       nullptr, OPEN_EXISTING, 0, nullptr);
                if (h == INVALID_HANDLE_VALUE) {
                    continue;
                }
                HIDD_ATTRIBUTES attrs{};
                attrs.Size = sizeof(attrs);
                if (HidD_GetAttributes(h, &attrs) && (attrs.VendorID != 0 || attrs.ProductID != 0)) {
                    const QString vidPid = formatVidPid(attrs.VendorID, attrs.ProductID);
                    EntryAccum &acc = byVidPid[vidPid];
                    acc.vid = attrs.VendorID;
                    acc.pid = attrs.ProductID;
                    acc.vidPid = vidPid;
                    acc.hasHid = true;

                    wchar_t prodBuf[256]{};
                    wchar_t mfgBuf[256]{};
                    if (HidD_GetProductString(h, prodBuf, sizeof(prodBuf))) {
                        prodBuf[255] = L'\0';
                        const QString p = QString::fromWCharArray(prodBuf).trimmed();
                        if (!isGenericWinLabel(p) && acc.hidName.isEmpty()) {
                            acc.hidName = p;
                        }
                    }
                    if (HidD_GetManufacturerString(h, mfgBuf, sizeof(mfgBuf))) {
                        mfgBuf[255] = L'\0';
                        const QString m = QString::fromWCharArray(mfgBuf).trimmed();
                        if (!isGenericWinLabel(m) && acc.manufacturer.isEmpty()) {
                            acc.manufacturer = m;
                        }
                    }

                    const QString colTag = QStringLiteral("hid%1").arg(acc.hidNodes.size());
                    acc.hidNodes.append(colTag);
                }
                CloseHandle(h);
            }
            SetupDiDestroyDeviceInfoList(ifInfo);
        }
    }
#endif
    if (usbRoot.exists()) {
        const QStringList entries = usbRoot.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QString &entry : entries) {
            if (entry.contains(QLatin1Char(':'))) {
                continue;
            }
            const QString devDir = usbRoot.filePath(entry);
            uint16_t vid = 0;
            uint16_t pid = 0;
            if (!parseHex16(readTrimmedFile(devDir + QStringLiteral("/idVendor")), vid) ||
                !parseHex16(readTrimmedFile(devDir + QStringLiteral("/idProduct")), pid)) {
                continue;
            }
            const QString devClass = readTrimmedFile(devDir + QStringLiteral("/bDeviceClass")).toLower();
            if (devClass == QLatin1String("09")) {
                continue; // Skip USB hubs
            }

            const QString vidPid = formatVidPid(vid, pid);
            EntryAccum &acc = byVidPid[vidPid];
            acc.vid = vid;
            acc.pid = pid;
            acc.vidPid = vidPid;
            acc.hasUsb = true;

            const QString man = readTrimmedFile(devDir + QStringLiteral("/manufacturer"));
            const QString prod = readTrimmedFile(devDir + QStringLiteral("/product"));
            if (!man.isEmpty() && acc.manufacturer.isEmpty()) acc.manufacturer = man;
            if (!prod.isEmpty() && acc.product.isEmpty()) acc.product = prod;

            QDir devDirObj(devDir);
            const QStringList subDirs = devDirObj.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
            for (const QString &sub : subDirs) {
                if (!sub.contains(QLatin1Char(':'))) {
                    continue;
                }
                const QString ifaceDir = devDirObj.filePath(sub);
                const QString ifaceClass = readTrimmedFile(ifaceDir + QStringLiteral("/bInterfaceClass")).toLower();
                const QString lbl = interfaceClassLabel(ifaceClass);
                if (!lbl.isEmpty() && !acc.ifaceLabels.contains(lbl)) {
                    acc.ifaceLabels.append(lbl);
                }
                if (ifaceClass == QLatin1String("01")) {
                    acc.hasAudioClass = true;
                } else if (ifaceClass == QLatin1String("0e")) {
                    acc.hasVideoClass = true;
                } else if (ifaceClass == QLatin1String("03")) {
                    acc.hasHid = true;
                    const QString proto = readTrimmedFile(ifaceDir + QStringLiteral("/bInterfaceProtocol")).toLower();
                    if (proto == QLatin1String("01")) {
                        acc.hasKeyboardProto = true;
                    } else if (proto == QLatin1String("02")) {
                        acc.hasMouseProto = true;
                    }
                }
            }
        }
    }

    // 2. Scan all HID devices from /sys/class/hidraw (covers USB HID, Bluetooth HID, etc.)
    QDir hidRoot(m_sysfsHidrawRoot);
    if (hidRoot.exists()) {
        const QStringList entries = hidRoot.entryList({QStringLiteral("hidraw*")},
                                                      QDir::Dirs | QDir::NoDotAndDotDot,
                                                      QDir::Name);
        for (const QString &entry : entries) {
            const QString uevent = readTrimmedFile(hidRoot.filePath(entry) + QStringLiteral("/device/uevent"));
            uint16_t bus = 0, vid = 0, pid = 0;
            bool hasId = false;
            QString hidName;
            for (const QString &line : uevent.split(QLatin1Char('\n'))) {
                if (line.startsWith(QLatin1String("HID_ID="))) {
                    hasId = parseHidIdLine(line.mid(7), bus, vid, pid);
                } else if (line.startsWith(QLatin1String("HID_NAME="))) {
                    hidName = line.mid(9).trimmed();
                }
            }
            if (!hasId || (vid == 0 && pid == 0)) {
                continue;
            }

            const QString vidPid = formatVidPid(vid, pid);
            EntryAccum &acc = byVidPid[vidPid];
            acc.vid = vid;
            acc.pid = pid;
            acc.vidPid = vidPid;
            acc.hasHid = true;
            if (bus == 0x0005) {
                acc.isBluetoothHid = true;
            }
            if (!hidName.isEmpty() && acc.hidName.isEmpty()) {
                acc.hidName = hidName;
            }
            if (!acc.hidNodes.contains(entry)) {
                acc.hidNodes.append(entry);
            }
        }
    }

    QList<SystemHardwareDevice> out;
    out.reserve(byVidPid.size());
    for (auto it = byVidPid.constBegin(); it != byVidPid.constEnd(); ++it) {
        const EntryAccum &acc = it.value();
        SystemHardwareDevice dev;
        dev.vidPid = acc.vidPid;
        dev.hasUsb = acc.hasUsb;
        dev.hasHid = acc.hasHid;
        dev.isBluetoothHid = acc.isBluetoothHid;

        if (acc.hasUsb && acc.hasHid) {
            dev.busLabel = QStringLiteral("USB + HID");
        } else if (acc.isBluetoothHid) {
            dev.busLabel = QStringLiteral("HID (Bluetooth)");
        } else if (acc.hasHid) {
            dev.busLabel = QStringLiteral("HID");
        } else {
            dev.busLabel = QStringLiteral("USB");
        }

        QStringList details;
        if (!acc.hidNodes.isEmpty()) {
            if (acc.hidNodes.size() <= 2) {
                details.append(acc.hidNodes.join(QStringLiteral(", ")));
            } else {
                details.append(QStringLiteral("%1..%2 (%3)")
                                   .arg(acc.hidNodes.first(), acc.hidNodes.last())
                                   .arg(acc.hidNodes.size()));
            }
        }
        for (const QString &il : acc.ifaceLabels) {
            if (il != QLatin1String("HID")) {
                details.append(il);
            }
        }
        dev.detailLabel = details.join(QStringLiteral(" · "));

        if (const KnownWiredPreset *preset = findKnownPreset(acc.vid, acc.pid)) {
            dev.displayName = QString::fromUtf8(preset->name);
            dev.suggestedIcon = preset->icon;
            dev.defaultHubUrl = QString::fromUtf8(preset->hubUrl);
        } else {
            if (!acc.product.isEmpty()) {
                if (!acc.manufacturer.isEmpty() &&
                    !acc.product.startsWith(acc.manufacturer, Qt::CaseInsensitive)) {
                    dev.displayName = acc.manufacturer + QLatin1Char(' ') + acc.product;
                } else {
                    dev.displayName = acc.product;
                }
            } else if (!acc.hidName.isEmpty()) {
                dev.displayName = acc.hidName;
            } else {
                const QString fromDb = lookupUsbIdsName(acc.vid, acc.pid);
                if (!fromDb.isEmpty()) {
                    dev.displayName = fromDb;
                } else if (!acc.manufacturer.isEmpty()) {
                    dev.displayName = QStringLiteral("%1 (%2)").arg(acc.manufacturer, acc.vidPid);
                } else {
                    dev.displayName = trText("Device %1", "Пристрій %1").arg(acc.vidPid.toUpper());
                }
            }
            const QString combinedLower =
                (acc.manufacturer + QLatin1Char(' ') + acc.product + QLatin1Char(' ') +
                 acc.hidName + QLatin1Char(' ') + dev.displayName)
                    .toLower();
            dev.suggestedIcon = inferHardwareIcon(acc.vid,
                                                  combinedLower,
                                                  acc.hasKeyboardProto,
                                                  acc.hasMouseProto,
                                                  acc.hasAudioClass,
                                                  acc.hasVideoClass);
            dev.defaultHubUrl = guessWiredHubUrl(acc.vid, combinedLower);
        }

        out.append(dev);
    }

    // Sort HID devices first, then by display name / VID:PID for quick browsing
    std::sort(out.begin(), out.end(), [](const SystemHardwareDevice &a, const SystemHardwareDevice &b) {
        if (a.hasHid != b.hasHid) {
            return a.hasHid && !b.hasHid;
        }
        return a.vidPid < b.vidPid;
    });
    return out;
}

QList<DiscoveredDevice> UsbWiredProvider::discover() {
    QList<DiscoveredDevice> result;
    const QList<SystemHardwareDevice> all = enumerateAllUsbAndHid();

    for (const SystemHardwareDevice &hw : all) {
        if (!hw.hasUsb) {
            continue;
        }
        uint16_t vid = 0;
        uint16_t pid = 0;
        if (!parseVidPid(hw.vidPid, vid, pid)) {
            continue;
        }
        const bool isRecognizedAudio =
            hw.detailLabel.contains(QLatin1String("Audio")) &&
            isRecognizedUsbAudioPeripheral(vid, hw.displayName.toLower());
        if (!hw.hasHid && !isRecognizedAudio) {
            continue;
        }
        // Skip wireless Link receivers handled natively by KeychronHidProvider
        if ((vid == 0x3434 || vid == 0x362D) && pid == 0xD030) {
            continue;
        }
        if (isClaimedByProfile(vid, pid)) {
            continue;
        }

        DiscoveredDevice dev;
        dev.id = QStringLiteral("usb:") + hw.vidPid;
        dev.defaultName = hw.displayName;
        dev.icon = hw.suggestedIcon;
        dev.provider = providerType();
        dev.sourceId = hw.vidPid;
        dev.connected = true;
        dev.isWiredOnly = true;
        dev.defaultHubUrl = hw.defaultHubUrl;
        dev.claimedVidPids = {hw.vidPid.toLower()};
        result.append(dev);
    }

    std::sort(result.begin(), result.end(), [](const DiscoveredDevice &a, const DiscoveredDevice &b) {
        return a.sourceId < b.sourceId;
    });
    return result;
}

std::optional<DeviceReading> UsbWiredProvider::pollDevice(const QString &sourceId, bool) {
    DeviceReading reading;
    if (sourceId.trimmed().compare(QLatin1String("manual"), Qt::CaseInsensitive) == 0) {
        reading.state = DeviceState::Active;
        return reading;
    }

    uint16_t vid = 0;
    uint16_t pid = 0;
    if (!parseVidPid(sourceId, vid, pid)) {
        reading.state = DeviceState::Disconnected;
        return reading;
    }

    const bool present = isUsbDevicePresent(vid, pid) || isHidDevicePresent(vid, pid);
    reading.state = present ? DeviceState::Active : DeviceState::Disconnected;
    return reading;
}

} // namespace bw
