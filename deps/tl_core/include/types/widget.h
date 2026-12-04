///@file
#ifndef INC_WIDGET_H_
#define INC_WIDGET_H_
#pragma once

#include "vmap.h"
#include "venum.h"
#include "app/flow_runner.h"
#include "types/result.h"
#include "types/attitude.h"
#include "types/vset.h"
#include "types/vlist.h"
#include "ui/roi.h"
#include "utils/lib_export.h"
#include "utils/data_bind.h"
#include "utils/ignore_time.h"
#include "nlohmann/json.hpp"
#include "calib/calibWrapper.h"
#include <initializer_list>
#include <memory>
#include <vector>
#include <functional>
#ifdef HAVE_QT
#   include <QPixmap>
#   include <QWidget>
#endif
#ifdef HAVE_OPENCV
#include <opencv2/opencv.hpp>
#else
#   error "Please set TlLib_Dir_OpenCV to the opencv install directory"
#endif



class Task;
class Flow;
class Scene;
class Image;
class Project;
class WidgetUi;
class WidgetDialog;
struct Roi;
struct Osd;
struct ColorCache;

/// Widget配置窗口使用的功能
enum class WidgetFeatures {
    kNone              = 0x0000,
    kCloseButton       = 0x0001, ///< 加入关闭按钮（默认ImageController上）
    kZoomButtons       = 0x0002, ///< 加入缩放按钮（默认ImageController上）
    kRoiButtons        = 0x0004, ///< 加入Roi按钮（默认ImageController上）
    kSelectTasks       = 0x0008, ///< 加入任务选择按钮（默认ImageController上，已废弃）
    kSelectInputImage  = 0x0010, ///< 加入输入图像选择下拉框
    kLabelButtons      = 0x0020, ///< 加入标签按钮（默认ImageController上）
    kReloadScript      = 0x0040, ///< 加入重载脚本按钮，仅脚本组件有效
    kReadonly          = 0x0080, ///< 使 ImageController 只读
    kSelectVisualVars  = 0x0200, ///< 加入可视变量选择按钮
    kHideToolbar       = 0x0400, ///< 默认隐藏工具栏
    kSelectOutputImage = 0x0800, ///< 加入输出图像选择下拉框

    // 以下为兼容性保留，不再使用
    kSelectImages      = 0x0010, ///< 加入输入图像选择下拉框（同kSelectInputImage，保持兼容）
    kVarSelector       = 0x0100, ///< 加入任务图片和变量选择按钮（按钮内部再根据 kSelectOutputImage, kSelectVars 区分）
};

//using WidgetCallback = std::function<void(const std::shared_ptr<TaskData> &)>;

struct EXPORTED TaskRunner {
    virtual ~TaskRunner(){}
    // 报告流程出错（Not good）
    virtual void reportNg(const std::string &error) = 0;
    // 报告流程部分出错（Not all good）
    virtual void reportNag(const std::string &error) = 0;
    // 激活后续所有任务
    virtual void callNextAll() = 0;
    // 激活后续某些任务
    virtual void callNext(const std::vector<std::shared_ptr<Task>> &tasks) = 0;
    // 激活后续某些任务
    template<typename ...TASK, typename = typename std::enable_if<(sizeof...(TASK) > 0)>::type>
    void callNext(const std::shared_ptr<TASK> &...task) {
        std::vector<std::shared_ptr<Task>> tasks = { task... };
        this->callNext(tasks);
    }

    // 不自动激活后续任务
    virtual void disableAutoNext() = 0;
    // 是否已经暂停自动激活后续流程
    virtual bool isAutoNextDisabled() const = 0;
    // 是否已经唤起后续任务
    virtual bool isNextCalled() const = 0;

    // 获取运行结果（callNextAll， callNext，或 error）
    virtual Result result() const = 0;
    // 获取运行模式（状态）
    virtual FlowRunner::RunMode getRunMode() = 0;
};

/// 工具组件的基类定义
class EXPORTED Widget
    : public std::enable_shared_from_this<Widget>
    , public BindingData {
public:
    /// 工具组件所在的模块类型
    enum ModuleType {
        kJsModule       = 0,         ///< 由js实现的工具组件模块
        kDllModule      = 1,         ///< 由dll实现的工具组件模块
        kInternalModule = 2
    };

    /// 工具组件类型
    struct WidgetType {
        std::string     name_;       ///< 工具组件类型名称
        std::string     modulePath_; ///< 模块所在的文件路径
        enum ModuleType moduleType_; ///< 模块类型

        EXPORTED nlohmann::json saveToJson() const;
        EXPORTED static WidgetType loadFromJson(const nlohmann::json &json);
    };

    /// Widget刷新模式
    enum RefreshMode {
        kOnlyThis     = 0,           ///< 仅刷新当前任务
        kThisAndLater = 1,           ///< 刷新当前任务和后续任务
        kOnFlow       = 2            ///< 刷新所属流程
    };

    Widget(const std::shared_ptr<Task> &task, int instanceId, const Widget::WidgetType &widgetType);
    Widget(const Widget &) = delete;
    static std::shared_ptr<Widget> newInstance(const std::shared_ptr<Task> &task, int instanceId, const Widget::WidgetType &widgetType);
    std::string toString() const;

    virtual ~Widget();

    /// 重置变量
    virtual void resetVariables();

    /// 运行工具组件
    /// 当工具组件需要输出结果时，调用 updateOutputImage() 输出
    /// 基类的默认实现：运行工具组件，运行完，并按照默认方式唤起下一任务节点
    virtual void run();

    /// 流程停止命令通知
    virtual void onFlowBreak();
    /// 流程暂停命令通知
    virtual void onFlowCmdPause();

    /// 获取运行模式
    FlowRunner::RunMode getRunMode();

    /// 流程开始运行事件
    virtual void onFlowStarted();
    /// 流程结束运行事件
    virtual void onFlowStopped();
    /// 流程一轮暂停事件
    virtual void onFlowPaused();
    /// 流程一轮重启时间
    virtual void onFlowResume();
    /// 流程开始运行一轮事件
    virtual void onRoundStarted();
    /// 流程结束运行一轮事件
    virtual void onRoundStopped();

    /// 流程报告NG
    virtual void onNg();

    /// 流程报告NAG
    virtual void onNag();

    /// 流程是否在运行
    bool isRunning() const;

    /// 设定（当前run函数中）忽略的运行统计时间
    void setIgnoredPeriod(
        const IgnoredTime::Period &period,
        const std::string &reason = std::string());
    /// 获取（当前run函数中）忽略的运行统计时间
    const std::list<IgnoredTime::Period> &getIgnoredPeriods(std::string &reason) const;

    /// 运行组件配置框
    virtual void showConfigDialog(QWidget *parent = nullptr);

    /// 确认组件配置框
    virtual void acceptConfigDialog();

    /// 取消组件配置框
    virtual void cancelConfigDialog();

    /// 工具组件若需获取运行时的环境参数，可从 TaskRuntime::getThreadLocal() 获取
#ifdef HAVE_QT
    /// 此处函数不可为virtual，以防止没有HAVE_QT时，虚函数表对不齐
    /// 运行组件配置框（使用通用模板，只需提供配置区的创建函数）
    void showConfigDialogByTemplate(QWidget *parent,
                                    const std::function<QWidget *(WidgetDialog *parent, int features)> &newConfig,
                                    const std::function<QWidget *(WidgetDialog *parent, int features)> &newContent,
                                    int features,
                                    int *suggestWidth = nullptr);

    WidgetUi *getWindow() const;
    void setWindow(WidgetUi *widget);

    ///< 保存显示图片（isExactAsWindow: true, 窗口原样显示; isExactAsWindow, 调整到图片范围显示）
    QImage saveToPixmap(bool isExactAsWindow, float zoom = 1, const QSize &maxSize = QSize());
    // TODO(may not implement for ever): 快速版的保存办法（不画图，只保存数据）
    Snapshot saveToSnapshot(float zoom = 1, const QSize &maxSize = QSize());
#endif

    /// 获取输入的图像（线程安全）
    std::shared_ptr<Image> getInputImage() const;
    /// 更新输出（和显示）的图像（线程安全）
    void updateOutputImage(const std::shared_ptr<Image> &image);
    /// 更新输出（并显示）的图像（线程安全）
    void updateOutputImage(const std::string &name, const std::shared_ptr<Image> &image);
    /// 获取输入的图像的变量名
    std::string getInputImageVar() const;
    /// 获取输出的图像的变量名
    std::string getOutputImageVar() const;

    /// 获取关联的任务
    std::shared_ptr<Task> getTask() const;

    std::shared_ptr<CCalibWrapper> getCalibWrapper() const;  //add by csping

    /// 设定实例的用户名称
    virtual Result setCustomName(const std::string &customName);
    /// 实例的用户名称
    virtual std::string customName() const;
    /// 实例id（本实例id为同类工具的递增序号，不同类型的工具可能重复，加上类型的，可以用instanceName代替）
    virtual int instanceId() const;
    /// 实例系统名称
    virtual std::string instanceName(bool useSpace = false) const;
    /// 实例本地化的系统名称
    virtual std::string instanceLocalName(bool useSpace = false) const;
    /// 变量前缀（固定的)
    virtual std::string varPrefix() const;
    /// 变量前缀（经用户名称转换，可能变化）
    virtual std::string varHumanReadablePrefix() const;

    /// 默认的组件属性
    WidgetFeatures defaultFeatures();

    DataProperty<std::string>       name_;                  ///< 组件英文名称
    DataProperty<std::string>       localName_;             ///< 组件翻译名称
    DataProperty<std::string>       description_;           ///< 组件描述

    DataProperty<std::string>       customName_;            ///< 组件实例名称

    DataProperty<std::string>       groupName_;             ///< 分组英文名称
    DataProperty<std::string>       localGroupName_;        ///< 分组中文名称

    std::string                     logo_;                  ///< 组件静态logo路径
    std::string                     order_;                 ///< 组件排序（按照字符顺序）
    bool                            isHidden_;              ///< 是否为隐藏组件

    std::weak_ptr<Task>             task_;                  ///< 所属任务

    std::weak_ptr<Task>             callerTask_;            ///< 运行该组件的前置任务
    size_t                          concurrentIndex_;       ///< 运行该组件时并发调用的序列号
    bool                            isStickyResult_;        ///< 运行该组件时是否要保持原有状态
    std::shared_ptr<TaskRunner>     taskRunner_;            ///< 任务运行器

    // 工具组件的变量表，在运行时不变
    // 运行时变化的参数在task对象里（TODO：合二为一？）
    std::shared_ptr<VariantMap>     cfgTable_;              ///< 动态变量表

    // 变量表中的变量，集成的组件会补充
    DataProperty<std::string>       comment_;               ///< 组件注解
    DataProperty<double>            zoom_;                  ///< 主显示图放大倍数
    DataProperty<cv::Point2f>       zoomCenter_;            ///< 主显示图放大区域中心在整体图像的位置（比例 0 - 1）
    DataProperty<QSizeF>            imageSize_;             ///< 主显示图分辨率大小
    DataProperty<std::string>       selectInputImage_;      ///< 选择输入的主显示图（变量）
    DataProperty<std::string>       selectOutputImage_;     ///< 选择输出的主显示图（变量）
    DataProperty<std::string>       customerLogo_;          ///< 定制动态显示的logo路径

    // rois_ 和 rois0_ 中记录的值，均为图像坐标，并且相对于图像原点
    // 注意： rois0_ 运行时是不变的
    //        rois_ 运行时是变化的
    //        roiAttitudes_ 实际指向的姿态可能是变化的
    VList<std::shared_ptr<Roi>>     rois_;                  ///< roi区域列表（动态）
    std::shared_ptr<VStrSet>        roiAttitudes_;          ///< roi绑定的姿态变量
    VList<std::shared_ptr<Roi>>     rois0_;                 ///< roi绑定时区域列表

    VList<std::shared_ptr<Roi>>     refRois_;               ///< roi引用区域列表
    VStrSet                         refRoiVars_{ LOC };     ///< roi引用变量列表
    VList<std::shared_ptr<Roi>>     labelAreas_;            ///< 标签区域列表
    VList<std::shared_ptr<Osd>>     osds_;                  ///< 附着显示层列表（默认层）
    VMap<std::shared_ptr<Osd>>      osdsEx_;                ///< 附着显示层列表（可增加名字的）

    DataProperty<bool>              isOsdLabelVisible_;     ///< 是否显示OSD标签
    DataProperty<bool>              isExcludeVariable_;     ///< 是否排除自身变量

    VSet<std::string>               hiddenLayers_;          ///< 不显示的图层

    WidgetType                      widgetType_;            ///< 组件类型数据


    std::string                     slaveWidgetType_;       ///< 关联的组件类型（例如“循环开始”附加一个“循坏结束”）
    /// 生成附加类型的用户名称（详见slaveWidgetType_）
    virtual std::string makeSlaveCustomName() const;


    ///< 数据转存json对象
    virtual nlohmann::json saveToJson() const;
    ///< 数据由json重建
    virtual void loadFromJson(const nlohmann::json &json);

    ///> 数据导出到文件
    virtual Result exportToFile(const std::string &path);
    ///< 从文件导入数据
    virtual Result importFromFile(const std::string &path);

    ///< 获取要保存的变量名
    virtual std::set<std::string> getPersistVarNames() const;
    ///< 设定数据表里需要持久化的变量
    virtual void setPersist(const std::string &varName);
    ///< 设定数据表里需要持久化的变量
    virtual void setPersist(const std::initializer_list<std::string> &varNames);
    ///< 保存数据表里需要持久化的变量
    virtual void savePersist();

    // 获取参考姿态列表
    struct RefAttitudes {
        // 是否有参考姿态变量
        bool hasRefVar_;
        // 参考姿态列表（注意：即使hasRefVar_ = true，此列表也可能为空）
        std::vector<std::shared_ptr<Attitude>> attitudes_;
    };
    RefAttitudes getAttitudes() const;
    // 是否有参考姿态变量
    bool hasAttitudes() const;
    // 是否有参考姿态变量，并且姿态数组为空
    bool hasEmptyAttitudes() const;

    ///< 获取所有Roi区域（包含引用的）
    std::vector<std::shared_ptr<Roi>> getAllRois() const;
    ///< 获取姿态转换的Roi区域（包含引用的）
    std::vector<RoiGroup> getRoiGroups() const;

    ///< 获取所有标签区域
    std::vector<std::shared_ptr<Roi>> getAllLabelAreas() const;

    ///< （流程外）用刷界面方式强制调用一次run函数
    // 注意：此函数需要用户输入触发，否则可能无效果
    virtual void forceRunOnce(RefreshMode refreshMode);

    ///< （流程外）用刷界面方式强制调用一次run函数
    //  （即时在停止之中，也运行，注意不要绑定到变量自动运行，否则可以导致流程停不下来）
    // 注意：此函数需要用户输入触发，否则可能无效果
    virtual void forceRunOnceEx(RefreshMode refreshMode);

    ///< （流程内）用正常流程运行方式，调用一次run函数
    // 注意：1. 此函数需要用户输入触发，否则可能无效果
    //       2. 从暂停或停止状态运行，运行模式 RunMode = kNormalOneShot，
    //          但是如果流程已经在运行（kNormalLooply 或 kNormalOneShot），此函数不会改变运行状态
    virtual void runOnce(RefreshMode refreshMode);

    ///< 获取相对于widget的文件路径
    std::string getWidgetFile(const std::string &fileName);

    ///< Roi选择定义
    void setRoiSpecs(const std::initializer_list<RoiSpec> &roiSpecs);
    std::vector<RoiSpec> getRoiSpecs() const;

    enum UpdateSource {
        kFromDefault,
        kFromConfigAttitudes,
        kFromConfigRois0,
        kFromConfigRois,
    };

    ///< 根据 refRoiVars_ 生成 refRois_
    void updateRefRois();
    ///< 根据 rois_ 和 roiAttitudes_，更新rois0
    void updateRoi0(const std::shared_ptr<Roi> &roi);
    ///< 根据 rois_ 和 roiAttitudes_，更新rois0
    void updateRois0(UpdateSource updateSource);
    ///< 根据 rois0_ 和 roiAttitudes_，更新rois
    void updateRois(UpdateSource updateSource);
    ///< 根据 roiAttitudes_，更新姿态变量
    void updateAttitude();
    ///< 根据 roiAttitudes_，更新显示的姿态
    void updateAttitudeOsd();

    ///< 获取随机颜色管理器的颜色缓存
    std::shared_ptr<ColorCache> getColorCache();

    ///< 判断两个组件是否为关联组件
    static bool isAssociatedWidgets(const Widget &w0, const Widget &w1);
    ///< 通知系统将会用到的脚本引擎数量（便于优化）
    static void useScript(const std::string &widgetName, size_t count);
    ///< 获取将会用到的脚本引擎数量（便于优化）
    static size_t useScript(const std::string &widgetName);

    ///< 注册工具类型
    using NewWidget = std::function<std::shared_ptr<Widget>(const std::shared_ptr<Task> &task, int instanceId, const Widget::WidgetType &widgetType)>;
    static void registerWidget(const char *name, const NewWidget &newWidget);
    template<typename DerivedWidget>
    static void registerWidget(const char *name) {
        registerWidget(name, [](const std::shared_ptr<Task> &task, int instanceId, const Widget::WidgetType &widgetType) {
            return std::make_shared<DerivedWidget>(task, instanceId, widgetType);
        });
    }

protected:
    ///< 是否为用于处理图像的组件
    void setImageWidget(bool on);
    ///< 设定是否处理图像组件
    bool isImageWidget();

    // 利用roi抠图
    static bool getRoiImage(const Image &image,     // 输入：图像
                            const Roi &roi,         // 输入：roi区域列表
                            Image &roiImage,        // 输出：裁剪后的区域
                            cv::Rect2f &roiRect,    // 输出：roi区域的最小外接矩形（不包括原图片外区域）
                            bool tryInPlace = true  // 输入：true 输出图像尽量在原图上构建; false 不影响原图
    );

    // 利用roi抠图
    static bool getRoiImageRotated(const Image &image,              // 输入：图像
                                   const Roi &roi,                  // 输入：roi区域列表
                                   Image &roiImage,                 // 输出：裁剪后的区域
                                   cv::RotatedRect &roiRect,        // 输出：roi区域的最小外接矩形（不包括原图片外区域）
                                   bool tryInPlace = true,          // 输入：true 输出图像尽量在原图上构建; false 不影响原图
                                   bool isMarginTransparent = false // 输入：roi区域外的设置为透明区域
    );


    ///< 增加附着显示层
    void appendOsd(const std::shared_ptr<Osd> &osd);
    ///< 增加附着显示层
    void appendOsd(const std::string &name, const std::shared_ptr<Osd> &osd);
    ///< 增加附着显示层
    void appendOsd(const anypro::any &visiableObject);
    ///< 增加附着显示层
    void appendOsd(const std::string &name, const anypro::any &visiableObject);

    ///< 清理本工具实例的配置表中废弃项目
    template<class Derived>
    void cleanConfigTable() {
        const Derived widget(nullptr, 0, this->widgetType_);
        for (const auto name : cfgTable_->keys()) {
            if (!widget.cfgTable_->has(name)) {
                cfgTable_->remove(name);
            }
        }
    }

private:

    // 设定运行环境（一般无需用户调用，由TaskRunner 调用）
    void setRunEnv(const std::shared_ptr<Task> &callerTask,
                   const std::shared_ptr<TaskRunner> &taskRunner,
                   size_t concurrentIndex, // 并发调用的序列号
                   bool isStickyResult  // 是否要保持原有状态
    );
    // 调用运行函数（一般无需用户调用，由TaskRunner 调用）
    void callRun();
    /// 无保护模式下，调用工具组件，此函数特殊需要并行的时候调用，一般不要改写（注意：该函数调用时需要继承者自己做异常保护）
    virtual void concurrentRun(
        const std::shared_ptr<Task> &callerTask,
        size_t *concurrentIndex, // 并发调用的序列号
        bool *isStickyResult     // 是否要保持原有状态
    );
    friend class FlowRunner;

    class Impl;
    std::unique_ptr<Impl> impl_;

    AP_FRIEND;
};

template<>
struct mutex_trait<Widget> {
    using type = VariantMap::mutex_type;
    EXPORTED static type &get(const Widget &widget);
};

// 未经窗口实例化的组件, 仅保存json配置参数（留待以后实例化用）
class EXPORTED WindowlessWidget : public Widget {
public:
    WindowlessWidget();
    static std::shared_ptr<Widget> newInstance();

    // 数据转存json对象
    virtual nlohmann::json saveToJson() const;
    // 数据由json重建
    virtual void loadFromJson(const nlohmann::json &json);

    WidgetType     targetWidgetType_; // json指定的的即将构建的组件类型数据
    nlohmann::json jsonConfig_;
};

#ifdef HAVE_QT
Q_DECLARE_METATYPE(std::shared_ptr<Widget>)
#endif

#endif
