#include "ui/color_manager.h"
#include "utils/stringtool.h"
#include <set>
#include <QRgb>
#include <QColor>
#include "boost/bimap.hpp"
#include "utils/any_pro.h"
#include "utils/var_type.h"

std::string QColorToString(const QColor &color);
QColor QColorFromString(const std::string &str);

AP_REGISTRATION {
    anypro::registration::class_<QColor>("QColor")
        .constructor<>()
        .constructor<int, int, int, int>().default_arguments(255)
        .constructor([](int value) {
            return QColor::fromRgb(value);
        })
        .constructor([](const std::string &value) {
            return QColorFromString(value);
        })
        .property("red", &QColor::red, &QColor::setRed)
        .property("green", &QColor::green, &QColor::setGreen)
        .property("blue", &QColor::blue, &QColor::setBlue)
        .property("alpha", &QColor::alpha, &QColor::setAlpha); //TODO: 更多函数

    registerVarOp<QColor>()
        .toJson([](const anypro::any &variant) {
            QColor &value = anypro::rawCast<QColor>(variant);
            return QColorToJson(value);
        })
        .fromJson([](anypro::any &variant, const nlohmann::json &json) {
            QColor &value = anypro::rawCast<QColor>(variant);
            value = QColorFromJson(json);
        });

    anypro::register_convertor<std::string, QColor>([](const anypro::any &value) -> anypro::any {
        std::string sValue = anypro::any_cast<std::string>(value);
        return QColorFromJson(sValue);
    });
    anypro::register_convertor<QColor, std::string>([](const anypro::any &value) -> anypro::any {
        QColor &color = anypro::rawCast<QColor>(value);
        return QColorToString(color);
    });

    anypro::registration::class_<std::map<std::string, QColor>>()
        .constructor<>();
}

static constexpr struct {
    const char *name_;
    QRgb value_;
} g_colorMap[] = {
    { "black", 0x00000000 },
    { "navy", 0x00000080 },
    { "darkblue", 0x0000008B },
    { "mediumblue", 0x000000CD },
    { "blue", 0x000000FF },
    { "darkgreen", 0x00006400 },
    { "green", 0x00008000 },
    { "teal", 0x00008080 },
    { "darkcyan", 0x00008B8B },
    { "deepskyblue", 0x0000BFFF },
    { "darkturquoise", 0x0000CED1 },
    { "mediumspringgreen", 0x0000FA9A },
    { "lime", 0x0000FF00 },
    { "springgreen", 0x0000FF7F },
    { "aqua", 0x0000FFFF },
    { "cyan", 0x0000FFFF },
    { "midnightblue", 0x00191970 },
    { "dodgerblue", 0x001E90FF },
    { "lightseagreen", 0x0020B2AA },
    { "forestgreen", 0x00228B22 },
    { "seagreen", 0x002E8B57 },
    { "darkslategray", 0x002F4F4F },
    { "limegreen", 0x0032CD32 },
    { "mediumseagreen", 0x003CB371 },
    { "turquoise", 0x0040E0D0 },
    { "royalblue", 0x004169E1 },
    { "steelblue", 0x004682B4 },
    { "darkslateblue", 0x00483D8B },
    { "mediumturquoise", 0x0048D1CC },
    { "indigo", 0x004B0082 },
    { "darkolivegreen", 0x00556B2F },
    { "cadetblue", 0x005F9EA0 },
    { "cornflowerblue", 0x006495ED },
    { "mediumaquamarine", 0x0066CDAA },
    { "dimgray", 0x00696969 },
    { "slateblue", 0x006A5ACD },
    { "olivedrab", 0x006B8E23 },
    { "slategray", 0x00708090 },
    { "lightslategray", 0x00778899 },
    { "mediumslateblue", 0x007B68EE },
    { "lawngreen", 0x007CFC00 },
    { "chartreuse", 0x007FFF00 },
    { "aquamarine", 0x007FFFD4 },
    { "maroon", 0x00800000 },
    { "purple", 0x00800080 },
    { "olive", 0x00808000 },
    { "gray", 0x00808080 },
    { "skyblue", 0x0087CEEB },
    { "lightskyblue", 0x0087CEFA },
    { "blueviolet", 0x008A2BE2 },
    { "darkred", 0x008B0000 },
    { "darkmagenta", 0x008B008B },
    { "saddlebrown", 0x008B4513 },
    { "darkseagreen", 0x008FBC8B },
    { "lightgreen", 0x0090EE90 },
    { "mediumpurple", 0x009370DB },
    { "darkviolet", 0x009400D3 },
    { "palegreen", 0x0098FB98 },
    { "darkorchid", 0x009932CC },
    { "yellowgreen", 0x009ACD32 },
    { "sienna", 0x00A0522D },
    { "brown", 0x00A52A2A },
    { "darkgray", 0x00A9A9A9 },
    { "lightblue", 0x00ADD8E6 },
    { "greenyellow", 0x00ADFF2F },
    { "paleturquoise", 0x00AFEEEE },
    { "lightsteelblue", 0x00B0C4DE },
    { "powderblue", 0x00B0E0E6 },
    { "firebrick", 0x00B22222 },
    { "darkgoldenrod", 0x00B8860B },
    { "mediumorchid", 0x00BA55D3 },
    { "rosybrown", 0x00BC8F8F },
    { "darkkhaki", 0x00BDB76B },
    { "silver", 0x00C0C0C0 },
    { "mediumvioletred", 0x00C71585 },
    { "indianred", 0x00CD5C5C },
    { "peru", 0x00CD853F },
    { "chocolate", 0x00D2691E },
    { "tan", 0x00D2B48C },
    { "lightgrey", 0x00D3D3D3 },
    { "thistle", 0x00D8BFD8 },
    { "orchid", 0x00DA70D6 },
    { "goldenrod", 0x00DAA520 },
    { "palevioletred", 0x00DB7093 },
    { "crimson", 0x00DC143C },
    { "gainsboro", 0x00DCDCDC },
    { "plum", 0x00DDA0DD },
    { "burlywood", 0x00DEB887 },
    { "lightcyan", 0x00E0FFFF },
    { "lavender", 0x00E6E6FA },
    { "darksalmon", 0x00E9967A },
    { "violet", 0x00EE82EE },
    { "palegoldenrod", 0x00EEE8AA },
    { "lightcoral", 0x00F08080 },
    { "khaki", 0x00F0E68C },
    { "aliceblue", 0x00F0F8FF },
    { "honeydew", 0x00F0FFF0 },
    { "azure", 0x00F0FFFF },
    { "sandybrown", 0x00F4A460 },
    { "wheat", 0x00F5DEB3 },
    { "beige", 0x00F5F5DC },
    { "whitesmoke", 0x00F5F5F5 },
    { "mintcream", 0x00F5FFFA },
    { "ghostwhite", 0x00F8F8FF },
    { "salmon", 0x00FA8072 },
    { "antiquewhite", 0x00FAEBD7 },
    { "linen", 0x00FAF0E6 },
    { "lightgoldenrodyellow", 0x00FAFAD2 },
    { "oldlace", 0x00FDF5E6 },
    { "red", 0x00FF0000 },
    { "fuchsia", 0x00FF00FF },
    { "magenta", 0x00FF00FF },
    { "deeppink", 0x00FF1493 },
    { "orangered", 0x00FF4500 },
    { "tomato", 0x00FF6347 },
    { "hotpink", 0x00FF69B4 },
    { "coral", 0x00FF7F50 },
    { "darkorange", 0x00FF8C00 },
    { "lightsalmon", 0x00FFA07A },
    { "orange", 0x00FFA500 },
    { "lightpink", 0x00FFB6C1 },
    { "pink", 0x00FFC0CB },
    { "gold", 0x00FFD700 },
    { "peachpuff", 0x00FFDAB9 },
    { "navajowhite", 0x00FFDEAD },
    { "moccasin", 0x00FFE4B5 },
    { "bisque", 0x00FFE4C4 },
    { "mistyrose", 0x00FFE4E1 },
    { "blanchedalmond", 0x00FFEBCD },
    { "papayawhip", 0x00FFEFD5 },
    { "lavenderblush", 0x00FFF0F5 },
    { "seashell", 0x00FFF5EE },
    { "cornsilk", 0x00FFF8DC },
    { "lemonchiffon", 0x00FFFACD },
    { "floralwhite", 0x00FFFAF0 },
    { "snow", 0x00FFFAFA },
    { "yellow", 0x00FFFF00 },
    { "lightyellow", 0x00FFFFE0 },
    { "ivory", 0x00FFFFF0 },
    { "white", 0x00FFFFFF }
};


struct ColorMap {
    ColorMap() {
        for (size_t i = 0; i < sizeof(g_colorMap) / sizeof(g_colorMap[0]); ++i) {
            const auto &colorItem = g_colorMap[i];
            map_.insert({ colorItem.name_, colorItem.value_ });
        }
    }
    boost::bimap<std::string, QRgb> map_;
};



//bool operator<(const QColor &l, const QColor &r) {
//    return l.rgba() < r.rgba();
//}

class ColorManager::Impl {
public:
    // hsv, h 从 -25 ~ 25 度表现为红色，不参与颜色分配
    std::set<int> reservedColors_; //  其他保留不分配的颜色（根据h分量决定）

    std::shared_ptr<ColorCache> defaultColorCache_;
    std::shared_ptr<ColorCache> colorCache_;

    QColor randColor();
    QColor allocateColor();
};


ColorManager::ColorManager() 
    : impl_(new Impl) {
    impl_->defaultColorCache_ = std::make_shared<ColorCache>();
    impl_->colorCache_ = impl_->defaultColorCache_;
}

ColorManager::~ColorManager() {
}


// 随机分配一种颜色
QColor ColorManager::Impl::randColor() {
    Impl *impl_ = this;
    while (true) {
       // hsv, h 从 -25 ~ 25 度表现为红色，不参与颜色分配
       int hue = std::rand() % (360 - 50) + 25;
       if (impl_->reservedColors_.find(hue) == impl_->reservedColors_.end())
           return QColor::fromHsv(hue, 240, 240);
   }
}


// 按照顺序分配一种颜色
QColor ColorManager::Impl::allocateColor() {
    Impl *impl_ = this;
    while (true) {
        int hue = impl_->colorCache_->allocatedIndex_;
        // hsv, h 从 -25 ~ 25 度表现为红色，不参与颜色分配
        // 以质数53作为轮换增量
        impl_->colorCache_->allocatedIndex_ = ((impl_->colorCache_->allocatedIndex_ - 25) + 37) % (360 - 50) + 25;

        //LOG_DEBUG("impl_->colorCache_->allocatedIndex_= {}", impl_->colorCache_->allocatedIndex_);

        if (impl_->reservedColors_.find(hue) == impl_->reservedColors_.end())
            return QColor::fromHsv(hue, 240, 240);;
    }
}

// 按照类别分配颜色
QColor ColorManager::allocateColor(const QColor &color, const std::string &layerName, const std::string &toolClassName, int index) {
    if (color.isValid())
        return color;

    auto varLock = hi_unique_lock(impl_->colorCache_->mutex_);

    // 同一层的同一类型，分配同样的颜色
    auto &layerColors = impl_->colorCache_->cache_[layerName];
    const std::string &classNameWithIndex = fmt::format("{}.{}", toolClassName, index);
    QColor &typeColor = layerColors[classNameWithIndex];

    if (!typeColor.isValid()) {
        typeColor = impl_->allocateColor();
    }

    return typeColor;
}

// 保留某种颜色到分配的层, color无效，则该层自动分配
void ColorManager::reserveColor(const QColor &color, const std::string &layerName, const std::string &toolClassName, int index) {
    auto varLock = hi_unique_lock(impl_->colorCache_->mutex_);

    // 同一层的同一类型，分配同样的颜色
    auto &layerColors = impl_->colorCache_->cache_[layerName];
    const std::string &classNameWithIndex = fmt::format("{}.{}", toolClassName, index);
    layerColors[classNameWithIndex] = color;
}

// 将某种颜色加入不可分配列表
void ColorManager::reserveColor(const QColor &color) {
    impl_->reservedColors_.insert(color.hsvHue());
}


// 设置颜色值缓存器
void ColorManager::setColorCache(const std::shared_ptr<ColorCache> &colorCache) {
    impl_->colorCache_ = colorCache;
}

static const ColorMap &getColorMap() {
    static ColorMap s_colorMap;
    return s_colorMap;
}

nlohmann::json QColorToJson(const QColor &color) {
    return QColorToString(color);
}

QColor QColorFromJson(const nlohmann::json &json) {
    if (json.is_number_integer()) {
        int iValue = json.get<int>();
        return QColor::fromRgb(iValue);
    }
    else if (json.is_string()) {
        const std::string &sValue = trimCopy(json.get<std::string>());
        return QColorFromString(sValue);
    }
    else if (json.is_object()) {
        // 用默认结构解析办法
        VarOp varOp(anypro::type::get<QColor>());
        QColor color;
        anypro::any variant(&color);
        varOp.fromJson(variant, json);
        return color;
    }

    return QColor(); // 构造无效值
}

std::string QColorToString(const QColor &color) {
    if (!color.isValid())
        return "";

    // 按照16进制输出 #RRGGBB
    if (color.alpha() == 255) {
        // 查找颜色名
        QRgb rgb = color.rgb() & 0x00FFFFFF;
        const ColorMap &colorMap = getColorMap();
        auto found = colorMap.map_.right.find(rgb);
        if (found != colorMap.map_.right.end())
            return fmt::format("{}", found->second);

        return fmt::format("#{:02x}{:02x}{:02x}", color.red(), color.green(), color.blue());
    }

    // 按照rgba输出 rgba(r,g,b,a)
    return fmt::format("rgba({},{},{},{})", color.red(), color.green(), color.blue(), color.alpha());
}
QColor QColorFromString(const std::string &str) {
    // 查找颜色名
    const ColorMap &colorMap = getColorMap();
    auto found = colorMap.map_.left.find(str);
    if (found != colorMap.map_.left.end()) {
        return QColor::fromRgb(found->second);
    }

    else if (strStartWith(str, "rgba")
        || strStartWith(str, "rgb")) {
        int r = 0;
        int g = 0;
        int b = 0;
        int a = 0;
        if (std::sscanf(str.c_str(), "rgba(%d,%d,%d,%d)", &r, &g, &b, &a) == 4) {
            return QColor::fromRgb(r, g, b, a);
        }
        if (std::sscanf(str.c_str(), "rgb(%d,%d,%d)", &r, &g, &b) == 3) {
            return QColor::fromRgb(r, g, b);
        }
    }

    // 按照16进制输出
    else if (str.size() > 0) {
        std::string_view str2 = (str[0] == '#'
            ? std::string_view(&str[1], str.size() - 1)
            : std::string_view(&str[0], str.size()));
        // AARRGGBB
        if (str2.size() == 8) {
            char *end = nullptr;
            unsigned long lValue = std::strtoul(&str2[0], &end, 16);
            if (end == &str2[0] + str2.size()) {
                return QColor::fromRgba((QRgb)lValue);
            }
        }
        // #RRGGBB
        else if (str2.size() == 6) {
            char *end = nullptr;
            unsigned long lValue = std::strtoul(&str2[0], &end, 16);
            if (end == &str2[0] + str2.size()) {
                return QColor::fromRgb((QRgb)lValue);
            }
        }
        // #RGB
        else if (str2.size() == 3) {
            char *end = nullptr;
            unsigned long lValue = std::strtoul(&str2[0], &end, 16);
            if (end == &str2[0] + str2.size()) {
                int r = lValue / 256;
                int g = (lValue - r * 256) / 16;
                int b = lValue % 16;

                r = (r * 255 / 15);
                g = (g * 255 / 15);
                b = (b * 255 / 15);

                return QColor::fromRgb(r, g, b);
            }
        }
    }

    return QColor(); // 构造无效值
}


ColorCache::ColorCache()
    : allocatedIndex_(120 /* 初始hsv绿色 */) {
}

ColorCache &ColorCache::operator=(const ColorCache &right) {
    this->allocatedIndex_ = right.allocatedIndex_;
    this->cache_ = right.cache_;
    return *this;
}
