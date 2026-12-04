#ifndef INC_COLOR_MANAGER_H_
#define INC_COLOR_MANAGER_H_

#include "utils/lib_export.h"
#include "nlohmann/json.hpp"
#include "utils/hi_mutex.h"
#include <memory>
#include <string>
#include <QColor>

struct EXPORTED ColorCache;

class EXPORTED ColorManager {

public:
    ColorManager();
    ~ColorManager();

    // 随机分配一种颜色
    //QColor randColor();

    // 按照顺序分配一种颜色
    //QColor allocateColor();

    // 按照类别分配颜色
    QColor allocateColor(const QColor &color, const std::string &layerName, const std::string &toolClassName, int index);

    // 保留某种颜色到分配的层, color无效，则该层自动分配
    void reserveColor(const QColor &color, const std::string &layerName, const std::string &toolClassName, int index);

    // 保留某种颜色不参与分配
    void reserveColor(const QColor &color);

    // 设置颜色值缓存器
    void setColorCache(const std::shared_ptr<ColorCache> &colorCache);
private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

struct EXPORTED ColorCache : public std::enable_shared_from_this<ColorCache> {
    ColorCache();
    hi_mutex mutex_{ LOC };
    std::map<std::string, std::map<std::string, QColor>> cache_;
    int allocatedIndex_;
    ColorCache &operator=(const ColorCache &right);
};


EXPORTED nlohmann::json QColorToJson(const QColor &color);
EXPORTED QColor QColorFromJson(const nlohmann::json &json);

#endif
