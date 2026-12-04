#include "types/widget.h"
#include "types/task.h"
#include "app/task_runtime.h"
#include "types/flow.h"
#include "types/scene.h"
#include "types/project.h"
#include "utils/qt_utils.h"
#include "utils/cv_utils.h"
#include "utils/format.h"
#include "utils/log.h"
#include "utils/var_type.h"
#include "utils/obj_id.h"
#include "ui/image_controller.h"
#include "ui/roi.h"
#include "ui/osd.h"
#include "ui/widget_dialog.h"
#include "ui/widget_ui.h"
#include "ui/tl_application.h"
#include "ui/color_manager.h"
#include "utils/any_pro.h"
#include "utils/misc.h"
#include "utils/var_lock.h"
#include "utils/event_holder.h"
#ifndef HAVE_QT
#   error "QT is not enabled"
#endif
#include <future>
#include <atomic>
#include <regex>
#include <QString>
#include <QDir>
#include <QMessageBox>
#include <QFileDialog>

Q_DECLARE_METATYPE(std::shared_ptr<QWidget *>)

// widget所含姿态说明
// widget有很多涉及姿态相关的属性，包括：
//   - 引用的姿态变量
//         roiAttitudes_
//         RefAttitudes getAttitudes() const;
//   - 配置的ROI的姿态
//         rois0_[*]->getAttitude()
//   - 运行时的ROI的姿态（如有引用的姿态，则用配置ROI经引用的姿态扩展；否则等于配置的ROI）
//         rois_[*]->getAttitude()
//         impl_->roiAttitudes_
//   - 运行时的ROI的扩展数组的姿态（经引用的姿态扩展后）
//         std::vector<RoiGroup> getRoiGroups() const;

Widget::UpdateSource getUpdateSource(const boost::any &src, Widget::UpdateSource defaultValue) {
    if (src.type() == typeid(Widget::UpdateSource))
        return boost::any_cast<Widget::UpdateSource>(src);
    return defaultValue;
}


// 任务运行反馈代理，
//   1. 一旦任务出结果，就reset原始的任务反馈器，避免其占据资源不释放
//   2. 避免多次任务结束或任务ng
struct TaskProxyRunner : public TaskRunner {
    TaskProxyRunner() {
    }

    // 报告流程出错
    void reportNg(const std::string &error) override {
        auto taskRunner = wTaskRunner_.lock();
        if (taskRunner) {
            //sTaskRunner_.reset();
            taskRunner->reportNg(error);
            result_ = taskRunner->result();
        }
    }

    // 报告流程出错
    void reportNag(const std::string &error) override {
        auto taskRunner = wTaskRunner_.lock();
        if (taskRunner) {
            //sTaskRunner_.reset();
            taskRunner->reportNag(error);
            result_ = taskRunner->result();
        }
    }

    // 激活后续所有任务
    void callNextAll() override {
        auto taskRunner = wTaskRunner_.lock();
        if (taskRunner) {
            sTaskRunner_.reset();
            taskRunner->callNextAll();
            result_ = taskRunner->result();
        }
    }

    // 激活后续某些任务
    void callNext(const std::vector<std::shared_ptr<Task>> &tasks) override {
        auto taskRunner = wTaskRunner_.lock();
        if (taskRunner) {
            sTaskRunner_.reset();
            taskRunner->callNext(tasks);
            result_ = taskRunner->result();
        }
    }

    void disableAutoNext() override {
        auto taskRunner = wTaskRunner_.lock();
        if (taskRunner) {
            //sTaskRunner_.reset();
            taskRunner->disableAutoNext();
        }
    }

    // 是否已经暂停自动激活后续流程
    bool isAutoNextDisabled() const override {
        auto taskRunner = wTaskRunner_.lock();
        return taskRunner && taskRunner->isAutoNextDisabled();
    }

    // 是否已经唤起后续任务
    bool isNextCalled() const override {
        auto taskRunner = wTaskRunner_.lock();
        return (taskRunner == nullptr || taskRunner->isNextCalled());
    }

    Result result() const override {
        //auto taskRunner = wTaskRunner_.lock();
        return result_;
    }

    FlowRunner::RunMode getRunMode() override {
        auto taskRunner = wTaskRunner_.lock();
        if (taskRunner)
            return taskRunner->getRunMode();
        else {
            throw std::runtime_error("can not getRunMode after task is runned over, try use Widget::getRunMode() instead");
        }

    }

    std::shared_ptr<TaskRunner> sTaskRunner_;
    std::weak_ptr<TaskRunner> wTaskRunner_;
    Result result_;
};


class Widget::Impl {
public:
    Impl(Widget *thiz) : thiz_(thiz) {}
    std::atomic<bool>  isFlowStarted_; // 流程是否在运行中
    int                instanceId_;    // 组件实例序列号

    Widget            *thiz_;
    void              *window_;        // 所属窗口句柄（根据运行环境决定, 例如win32可直接转为HWND类型）
    std::weak_ptr<Project> project_;

    // 记录延迟forceRunOnce调用的参数
    struct RunOnceArgs {
        RunOnceArgs()
            : toCalled_(false)
            , mutex_(LOC) {}
        std::atomic<bool> toCalled_;
        hi_mutex          mutex_;
    };
    std::map<RefreshMode, RunOnceArgs> forceRunOnceArgs_;
    std::map<RefreshMode, RunOnceArgs> forceRunOnceExArgs_;
    std::map<RefreshMode, RunOnceArgs> runOnceExArgs_;
    std::shared_ptr<bool>            closed_;

    bool                             isImageWidget_;         // 是否为处理图像的组件

    // 姿态列表, nullptr表示没有绑定姿态变量
    //           数组（或空数组）表示根据姿态变量获取到的姿态
    std::shared_ptr<std::vector<std::shared_ptr<Attitude>>> attitudeList_;

    // thiz_->rois_的当前姿态（参考widget所含姿态说明）
    VList<std::shared_ptr<Attitude>> roiAttitudes_;

    std::vector<RoiSpec>             roiSpecs_;              // Roi选择定义
    std::map<std::string, RoiSpec>   roiSpecsMap_;           // Roi选择定义

    std::set<std::string>            persistVariables_;      // 持久化的变量
    std::set<std::string>            imageVariables_;        // 图像变量

    EventHolder                      refRoiChanged_;         // 参考roi改变
    EventHolder                      roiOrAttitudesChanged_; // rois或者参考姿态改变
    EventHolder                      rois0Changed_;          // rois0改变

    // 运行时临时存放的附着显示层
    std::shared_ptr<VList<std::shared_ptr<Osd>>> runTimeOsds_;   // 附着显示层列表（默认层）
    std::shared_ptr<VMap<std::shared_ptr<Osd>>>  runTimeOsdsEx_; // 附着显示层列表（可增加名字的）
    std::atomic<bool> runTimeOsdCleared_;                        // 重新设置osd标志

    // （当前run函数中）忽略的运行统计时间
    std::list<IgnoredTime::Period> ignoredPeriods_;
    std::string ignoredPeriodReason_; // （当前run函数中）忽略的运行统计时间

    std::shared_ptr<ColorCache> colorCache_;

    // 临时禁止对话框显示
    std::atomic<bool> configDialogForceHidden_;
    // 临时禁止对话框前的对话框尺寸
    QSize configDialogSize_;

    // 是否强制更新可视对象
    bool cheatVisualObjectAlways_ = false;

    void forceRunOnce(RefreshMode refreshMode, FlowRunner::RunCmd runCmd);

    // 更新姿态变量
    void updateAttitude();
    // 获取姿态变量
    Widget::RefAttitudes getAttitudes() const;
    Widget::RefAttitudes getAttitude0() const;

    // 检查roi配置是否合规
    Result checkRoiSpecs();

    // 更新（单个）姿态配置变量
    std::shared_ptr<Roi> getRoi0(const std::shared_ptr<Roi> &roi, const std::shared_ptr<Attitude> &attitude);
    void updateRoi0(const std::shared_ptr<Roi> &roi);

    // 更新姿态配置变量
    void updateRois0(UpdateSource updateSource);
    // 更新roi区域
    void updateRois(UpdateSource updateSource);

    // 更新姿态绑定的roi
    void updateAttitudeOsd();

    // 清除图像变量
    void removeImage();

    // run运行前处理
    void preRun();

    // run运行后处理（应可允许run主动调用，调用多次不出错）
    void updateRun();

    // 增加osd变量
    void appendOsd(bool &isFirst, const std::shared_ptr<Osd> &osd);
    void appendOsd(bool &isFirst, const std::string &name, const std::shared_ptr<Osd> &osd);
    void appendOsd(bool &isFirst, const std::string &text, const anypro::any &visiableObject);
    void appendOsd(bool &isFirst, const std::string &name, const std::string &text, const anypro::any &visiableObject);

    // 在配置对话框显示时运行函数
    void runInConfigDialog(const std::function<void(ImageController *imageController)> &callback);

    // 获取当前的对话框窗口
    static inline const char *CAMERA_DIALOG_NAME = "configureDialog";
    WidgetDialog *getWidgetDialog();
};

Widget::Widget(const std::shared_ptr<Task> &task, int instanceId, const Widget::WidgetType &widgetType)
    : BindingData(LOC)
    , isHidden_(false)
    , task_(task)
    , taskRunner_(std::make_shared<TaskProxyRunner>())
    , cfgTable_(VariantMap::newInstance(LOC))
    , roiAttitudes_(std::make_shared<VStrSet>(LOC))
    , widgetType_(widgetType)
    , slaveWidgetType_()
    , impl_(new Impl(this)) {
    TlApplication::assertGuiThread();

    LOG_DEBUG("Widget = {}\n", this);

    impl_->colorCache_ = std::make_shared<ColorCache>();
    impl_->isFlowStarted_ = false;
    impl_->instanceId_ = instanceId;
    impl_->window_ = nullptr;
    impl_->closed_ = std::make_shared<bool>(false);
    impl_->isImageWidget_ = true;
    impl_->configDialogForceHidden_ = false;
    if (task)
        impl_->project_ = task->getProject();

    const auto &cheatCode = CheatCode::get();
    impl_->cheatVisualObjectAlways_ = cheatCode.visualObjectAlways_;

    concurrentIndex_ = 0;
    isStickyResult_ = false;

    // 默认大小
    zoom_ = 1;
    zoomCenter_ = cv::Point2f(0.5, 0.5);
    imageSize_ = QSizeF(320, 240);

    selectInputImage_ = "[Previous Task]";
    selectOutputImage_ = "[Input Image]";

    isOsdLabelVisible_ = true;
    isExcludeVariable_ = true;
    hiddenLayers_.clear();

    // 无需用户关注的变量，用_结尾，不会显示在变量浏览器中
    cfgTable_->set("instanceId_", &impl_->instanceId_);
    cfgTable_->set("comment_", &comment_);
    cfgTable_->set("customName_", &customName_);
    cfgTable_->set("zoom_", &zoom_);                 //TODO：共享保护
    cfgTable_->set("zoomCenter_", &zoomCenter_);     //TODO：共享保护
    cfgTable_->set("customerLogo_", &customerLogo_); //TODO：共享保护
    cfgTable_->set("roiAttitudes_", roiAttitudes_);
    //随机颜色无清理机制在工程文件中造成垃圾堆积, 无需保存.
    //cfgTable_->set("colorCache_", &impl_->colorCache_->cache_);
    //cfgTable_->set("colorCacheIndex_", &impl_->colorCache_->allocatedIndex_);
    if(task)
        task->datTable_->set("osds", &osds_);
    setImageWidget(true);

    //selectInputImage_.onChanged([=] {
    //    this->forceRunOnce(Widget::kOnlyThis);
    //});

    //refRoiVars_.onChanged([=](const boost::any &src, EventType eventType, const boost::any &eventValue) {
    //    this->updateRefRois(getUpdateSource(src, UpdateSource::kFromConfigRois));
    //});

    //// 修改了姿态变量事件（是变量id本身，不是姿态变量指向的具体姿态）
    //impl_->roiOrAttitudesChanged_ += roiAttitudes_->onChanged([=] {
    //    impl_->updateAttitudeOsd();
    //    impl_->updateRois0();
    //});

    //impl_->roiOrAttitudesChanged_ += rois_.onChanged([=] {
    //    impl_->updateRois0();
    //});

    //impl_->rois0Changed_ += rois0_.onChanged([=](const boost::any &src, EventType eventType, const boost::any &eventValue) {
    //    LOG_TRACE("widget = {}", this);
    //    impl_->updateRois(getUpdateSource(src, UpdateSource::kFromConfigRois));
    //});
}

Widget::~Widget() {
    LOG_DEBUG("Widget = {} {}\n", this, this->instanceLocalName());
    impl_->refRoiChanged_.clear();
    impl_->roiOrAttitudesChanged_.clear();
    impl_->rois0Changed_.clear();

    // 清除配置表和数据表
    auto task = this->getTask();
    if (task) task->datTable_->clear();
    this->cfgTable_->clear();

    *impl_->closed_ = true;

    auto project = impl_->project_.lock();
    if (project)
        project->objIdCreator_.remove(this);
}

void Widget::resetVariables() {
}

std::shared_ptr<Widget> Widget::newInstance(const std::shared_ptr<Task> &task, int instanceId, const Widget::WidgetType &widgetType) {
    return std::shared_ptr<Widget>(new Widget(task, instanceId, widgetType));
}

std::string Widget::toString() const {
    return fmt::format("[Widget:{}]", name_);
}

std::shared_ptr<CCalibWrapper> Widget::getCalibWrapper() const
{
    std::shared_ptr<Task> task = task_.lock();
    return (task?task->getCalibWrapper() : nullptr);
}


void Widget::setRunEnv(const std::shared_ptr<Task> &callerTask,
                       const std::shared_ptr<TaskRunner> &taskRunner,
                       size_t concurrentIndex, // 并发调用的序列号
                       bool isStickyResult  // 是否要保持原有状态
    ) {
    if(callerTask != nullptr)
        callerTask_ = callerTask;
    concurrentIndex_ = concurrentIndex;
    isStickyResult_ = isStickyResult;
    const std::shared_ptr<TaskProxyRunner> &taskProxyRunner = std::dynamic_pointer_cast<TaskProxyRunner>(taskRunner_);
    taskProxyRunner->sTaskRunner_ = taskRunner;
    taskProxyRunner->wTaskRunner_ = taskRunner;
    taskProxyRunner->result_ = taskRunner->result();
}

void Widget::Impl::preRun() {
    this->ignoredPeriodReason_.clear();
    this->ignoredPeriods_.clear();

    {
        auto lock = hi_unique_lock(*thiz_);
        this->runTimeOsds_ = std::make_shared<VList<std::shared_ptr<Osd>>>(LOC);
        this->runTimeOsdsEx_ = std::make_shared<VMap<std::shared_ptr<Osd>>>(LOC);
        this->runTimeOsdCleared_ = false;
    }
    if (thiz_->isImageWidget() || this->cheatVisualObjectAlways_) {
        this->updateAttitude();
        this->updateRois(UpdateSource::kFromDefault);
        thiz_->updateRefRois();
    }
}


void Widget::Impl::updateRun() {
#if 0 // 移到ImageController::updateVarOsds()处理，此处无需预先转成osd
    // 自动加入姿态变量
    const std::vector<std::shared_ptr<Attitude>> &attitudes = getAttitudes();
    for (const auto &attitude : attitudes) {
        if (attitude != nullptr) {
            this->appendOsd("attitude", attitude);
        }
    }

    // 自动加入配置变量
    for (const auto &item : *cfgTable_) {
        const std::string &varName = item.first;
        const std::string &layerName = fmt::format("config: {}", varName);
        const anypro::any &varValue = item.second;
        this->appendOsd(varName, varValue);
    }

    // 自动加入数据变量
    std::shared_ptr<Task> task = getTask();
    if (task) {
        for (const auto &item : *task->datTable_) {
            const std::string &varName = item.first;
            const std::string &layerName = fmt::format("data: {}", varName);
            const anypro::any &varValue = item.second;
            this->appendOsd(varName, varValue);
        }
    }

    now = std::chrono::steady_clock::now();
    ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - start).count();
    start = now;
    LOG_INFO("{}: run duration of step 1 {} ms", this->customName(), ms);
#endif

    // 输出位置到变量
    // 运行时临时存放的附着显示层

    bool isOsdChanged = false;
    bool isOsdExChanged = false;

    if (thiz_->isImageWidget() || this->cheatVisualObjectAlways_) {
        auto lock = hi_unique_lock(*thiz_);
        std::shared_ptr<VList<std::shared_ptr<Osd>>> runTimeOsds(std::move(this->runTimeOsds_));
        std::shared_ptr<VMap<std::shared_ptr<Osd>>> runTimeOsdsEx(std::move(this->runTimeOsdsEx_));
        this->runTimeOsds_ = std::make_shared<VList<std::shared_ptr<Osd>>>(LOC);
        this->runTimeOsdsEx_ = std::make_shared<VMap<std::shared_ptr<Osd>>>(LOC);
        bool runTimeOsdCleared = this->runTimeOsdCleared_.exchange(true);

        {
            OnScopeExit onScopeExit = thiz_->osds_.scopedDisableChangedEvent();

            if (!runTimeOsdCleared && thiz_->osds_.size() > 0) {
                thiz_->osds_.clear();
                isOsdChanged = true;
            }
            for (const auto &osd : *runTimeOsds) {
                thiz_->osds_.push_back(osd);
            }
            isOsdChanged = (isOsdChanged || runTimeOsds->size() > 0);
        }

        {
            OnScopeExit onScopeExit = thiz_->osdsEx_.scopedDisableChangedEvent();
            //bool isRemoved = osdsEx_.remove("attitude");
            if (!runTimeOsdCleared && thiz_->osdsEx_.size() > 0) {
                thiz_->osdsEx_.clear();
                isOsdExChanged = true;
            }

            for (const auto &osd : *runTimeOsdsEx) {
                thiz_->osdsEx_.insert(osd);
            }
            isOsdExChanged = (isOsdExChanged || runTimeOsdsEx->size() > 0);
        }
    }

    if (isOsdChanged)
        thiz_->osds_.triggerChanged();

    if (isOsdExChanged)
        thiz_->osdsEx_.triggerChanged();

}


// 调用运行函数（一般无需用户调用，由TaskRunner 调用）
void Widget::callRun() {
    // 计时开始
    auto start = std::chrono::steady_clock::now();
    auto start0 = start;
    LOG_DEBUG("run check");

    auto task = getTask();

    impl_->preRun();

    // 不管run出现异常与否，结束时都要调用 updateRun 函数
    OnScopeExit onScopeExit([&] {
        auto now = std::chrono::steady_clock::now();
        long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - start).count();
        start = now;
        LOG_DEBUG("run duration of step 0 {} ms", ms);

        impl_->updateRun();

        now = std::chrono::steady_clock::now();
        ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - start).count();
        auto totalMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - start0).count();
        start = now;
        LOG_DEBUG("run duration of step 1 {} ms, total = {} ms", ms, totalMs);
    });

    // 检查roi是否满足规格
    const Result &roiSpecOk = impl_->checkRoiSpecs();
    if (!roiSpecOk) {
        if (this->getRunMode() != FlowRunner::RunMode::kRefreshUi) {
            taskRunner_->reportNg(roiSpecOk.message_);
        }
    }
    else {
        this->run();
    }

}


// 运行工具组件，运行完，并按照默认方式唤起下一任务节点
void Widget::run() {
    auto image = this->getInputImage();
    this->updateOutputImage(image);
}

void Widget::concurrentRun(
    const std::shared_ptr<Task> &callerTask,
    size_t *concurrentIndex, // 并发调用的序列号
    bool *isStickyResult     // 是否要保持原有状态
) {
    (void)callerTask;
    (void)concurrentIndex;
    (void)isStickyResult;
}


// 强制运行更新一张图片（仅未运行流程时有效）
// 同一次界面刷新周期内，会合并多次forceRunOnce调用为仅一次
void Widget::forceRunOnce(RefreshMode refreshMode) {
    impl_->forceRunOnce(refreshMode, FlowRunner::RunCmd::kRunRefreshUi);
}

///< （流程外）用刷界面方式强制调用一次run函数
//  （即时在停止之中，也运行，注意不要绑定到变量自动运行，否则可以导致流程停不下来）
void Widget::forceRunOnceEx(RefreshMode refreshMode) {
    impl_->forceRunOnce(refreshMode, FlowRunner::RunCmd::kForceRunRefreshUi);
}

// （流程内）用正常流程运行方式（RunMode != kRefreshUi），调用一次run函数
void Widget::runOnce(RefreshMode refreshMode) {
    impl_->forceRunOnce(refreshMode, FlowRunner::RunCmd::kFineRunOneShot);
}

// runCmd 只支持：
//  FlowRunner::RunCmd::kFineRunOneShot
//  FlowRunner::RunCmd::kForceRunRefreshUi
//  runCmd == FlowRunner::RunCmd::kRunRefreshUi
void Widget::Impl::forceRunOnce(RefreshMode refreshMode, FlowRunner::RunCmd runCmd) {
    // 程序加载过程中禁止刷新
    auto task = thiz_->getTask();
    if (!task) {
        return;
    }
    else {
        auto project = task->getProject();
        if (project->showProgress_)
            return;
    }

    // 尝试合并刷新
    Impl::RunOnceArgs *runOnceArgs = nullptr;

    if (runCmd == FlowRunner::RunCmd::kFineRunOneShot) {
        runOnceArgs = &this->runOnceExArgs_[refreshMode];
    }
    else if (runCmd == FlowRunner::RunCmd::kForceRunRefreshUi) {
        runOnceArgs = &this->forceRunOnceExArgs_[refreshMode];
    }
    else if (runCmd == FlowRunner::RunCmd::kRunRefreshUi) {
        runOnceArgs = &this->forceRunOnceArgs_[refreshMode];
    }
    else {
        return;
    }

    //{
    //    auto lock = hi_unique_lock(runOnceArgs->mutex_);
    //}

    bool old = runOnceArgs->toCalled_.exchange(true);
    if (old) return;

    std::weak_ptr<bool> weakClosed = this->closed_;
    // 利用timer合并多次运行为一次
    std::weak_ptr<Task> wTask = task;
    qSetTimeout(LOC, [=](const Loc &loc) {
        loc.trace();
        auto task = wTask.lock();
        auto closed = weakClosed.lock();
        if (task == nullptr || closed == nullptr || *closed) return;  // 窗口对象已关闭

        bool old = runOnceArgs->toCalled_.exchange(false);
        if (!old) return;


        auto project = task->getProject();
        auto scene = task->getScene();
        if (project && scene) {
            LOG_DEBUG("about to forceRunOnce");

            if (refreshMode == Widget::kOnlyThis)
                scene->runTask(runCmd, task);
            else if (refreshMode == Widget::kThisAndLater)
                scene->runFlow(runCmd, task->getFlow(), task);
            else if (refreshMode == Widget::kOnFlow)
                scene->runFlow(runCmd, task->getFlow(), nullptr);
        }

    }, 0) /* 不需要 .wait() */;

}


// 获取相对于widget的文件路径
std::string Widget::getWidgetFile(const std::string &fileName) {
    // 检查模块所在目录
    {
        QFileInfo fileInfo(QString::fromStdString(widgetType_.modulePath_));
        QDir dir = fileInfo.dir();
        QString filePath = dir.absoluteFilePath(QString::fromStdString(fileName));
        QFile file(filePath);
        if (file.exists())
            return filePath.toStdString();
    }

    // 安装目录/modules
    {
        // 安装目录/modules
        QDir modules = getFileInstallPath("modules");
        QString filePath = modules.absoluteFilePath(QString::fromStdString(fileName));
        QFile file(filePath);
        if (file.exists())
            return filePath.toStdString();
    }

    return fileName;
}


void Widget::setRoiSpecs(const std::initializer_list<RoiSpec> &roiSpecs) {
    auto varLock = hi_unique_lock(*this);
    impl_->roiSpecs_ = roiSpecs;
    impl_->roiSpecsMap_.clear();

    // 统一转成字符串格式的类型
    for (RoiSpec &roiSpec : impl_->roiSpecs_) {
        std::string roiType = (roiSpec.roiType_.type() == typeid(Roi::RoiType)
            ? Roi::roiTypeName(boost::get<Roi::RoiType>(roiSpec.roiType_))
            : boost::get<std::string>(roiSpec.roiType_));
        roiSpec.roiType_ = roiType;

        impl_->roiSpecsMap_.insert({ roiType, roiSpec });
    }
}

std::vector<RoiSpec> Widget::getRoiSpecs() const {
    auto varLock = hi_shared_lock(*this);
    return impl_->roiSpecs_;
}


// 流程停止命令通知
void Widget::onFlowBreak() {
}

// 流程暂停命令通知
void Widget::onFlowCmdPause() {
}

/// 获取运行模式
FlowRunner::RunMode Widget::getRunMode() {
    auto task = getTask();
    return task ? task->getRunMode() : FlowRunner::RunMode::kStopped;
}

// 流程开始运行事件
void Widget::onFlowStarted() {
    //PTW;
    impl_->isFlowStarted_ = true;

    auto runMode = this->getTask()->getFlowRunner()->getRunMode();
    if (runMode == FlowRunner::RunMode::kNormalLooply
        || runMode == FlowRunner::RunMode::kNormalOneShot) {
        impl_->removeImage();
        callerTask_.reset();
    }
}

// 流程结束运行事件
void Widget::onFlowStopped() {
    //PTW;
    std::dynamic_pointer_cast<TaskProxyRunner>(taskRunner_)->sTaskRunner_.reset();
    impl_->isFlowStarted_ = false;
}

// 流程一轮暂停事件
void Widget::onFlowPaused() {
    //PTW;
}

// 流程一轮重启时间
void Widget::onFlowResume() {
    //PTW;
}

// 流程开始运行一轮事件
void Widget::onRoundStarted() {
    //PTW;
}

// 流程结束运行一轮事件
void Widget::onRoundStopped() {
    //PTW;
}

// 流程报告NG
void Widget::onNg() {
    impl_->removeImage();
}

// 流程报告NAG
void Widget::onNag() {
    //impl_->removeImage();
}

void Widget::Impl::removeImage() {
    // 清除图片变量
    auto lock = hi_unique_lock(*thiz_);
    auto task = thiz_->task_.lock();
    if (task) {
#if 1
        // 根据设定的清除
        {
            auto lock = hi_unique_lock(*task->datTable_);
            for (const auto &varName : imageVariables_) {
                task->datTable_->remove(varName);
            }
            task->datTable_->remove("image");
            task->datTable_->remove("hidden_output_image_");
        }
        imageVariables_.clear();
#elif 0
        // 慢速
        const std::vector<std::string> &names = varGetMatchedNamesEx(
            typeGetNames<Image>(),
            { this->varPrefix() + ".data"},
            {},
            "_",
            false);
        for (const auto &name : names) {
            LOG_DEBUG("Remove name = {}", name);
            varRemove(name);
        }
#else
        //快速
        std::vector<std::string> varNames;
        for (const std::pair<std::string, anypro::any> &item : *task->datTable_) {
            const std::string &varName = item.first;
            const anypro::any &varValue = item.second;
            if (varIsMatched(varName, varValue, typeGetNames<Image>(), {}, {}, {}, "", ""))
                varNames.push_back(varName);
        }
        for (const std::string &varName : varNames) {
            task->datTable_->remove(varName);
        }
#endif
    }
}

// 流程是否在运行
bool Widget::isRunning() const {
    return impl_->isFlowStarted_;
}

/// 设定（当前run函数中）忽略的运行统计时间
void Widget::setIgnoredPeriod(
    const IgnoredTime::Period &period,
    const std::string &reason) {
    impl_->ignoredPeriods_.emplace_back(period);
    impl_->ignoredPeriodReason_ = reason;
    long long us = std::chrono::duration_cast<std::chrono::microseconds>(period.end_ - period.start_).count();
    if (us > 0) {
        LOG_INFO("ignored  period = {} us", us);
    }
}

// 获取（当前run函数中）忽略的运行统计时间
const std::list<IgnoredTime::Period> &Widget::getIgnoredPeriods(std::string &reason) const {
    reason = impl_->ignoredPeriodReason_;
    return impl_->ignoredPeriods_;
}

// 运行组件配置框
void Widget::showConfigDialog(QWidget *parent) {
    std::shared_ptr<Task> task = task_.lock();
    if(task) {
        if(parent == nullptr)
            parent = task->widget_->getWindow();

        QMessageBox::information(parent,
                                 QObject::tr("TL Vision Widget"),
                                 QObject::tr("Add widget configuration dialog here"),
                                 QMessageBox::StandardButton::Ok);
    }
}

// 确认组件配置框
void Widget::acceptConfigDialog() {

    TlApplication::runInGuiThread([&] {

        QWidget* widgetWindow = this->getWindow();
        if (widgetWindow == nullptr)
            return;

        // 检查配置对话框是否存在
        WidgetDialog* widgetDialog = dynamic_cast<WidgetDialog*>(widgetWindow->findChild<QDialog*>());
        if (widgetDialog == nullptr) {
            LOG_INFO("new widgetDialog for {}", widgetWindow);
            impl_->configDialogForceHidden_ = true;
            OnScopeExit onScopeExit([&] {
                impl_->configDialogForceHidden_ = false;
            });
            this->showConfigDialog();
            widgetDialog = dynamic_cast<WidgetDialog*>(widgetWindow->findChild<QDialog*>());
        }
        if (widgetDialog != nullptr) {
            // 参数更新生效,组件配置框自动退出
            widgetDialog->accept();
        }
    }, true);
}

// 取消组件配置框,参数恢复到老的配置
void Widget::cancelConfigDialog() {
    TlApplication::runInGuiThread([&] {

        QWidget* widgetWindow = this->getWindow();
        if (widgetWindow == nullptr)
            return;

        // 检查配置对话框是否存在
        WidgetDialog* widgetDialog = dynamic_cast<WidgetDialog*>(widgetWindow->findChild<QDialog*>());
        if (widgetDialog == nullptr) {
            impl_->configDialogForceHidden_ = true;
            OnScopeExit onScopeExit([&] {
                impl_->configDialogForceHidden_ = false;
                });
            this->showConfigDialog();
            widgetDialog = dynamic_cast<WidgetDialog*>(widgetWindow->findChild<QDialog*>());
        }
        if (widgetDialog != nullptr) {
            // 参数恢复,组件配置框自动退出
            widgetDialog->reject();
        }
     }, true);
}

// 运行组件配置框（使用通用模板，只需提供配置区的创建函数）
void Widget::showConfigDialogByTemplate(QWidget *parent,
                                        const std::function<QWidget *(WidgetDialog *parent, int features)> &newConfig,
                                        const std::function<QWidget *(WidgetDialog *parent, int features)> &newContent,
                                        int features,
                                        int *suggestWidth) {
    //if (!User::assertAuthorized("widget_config"))
    //    return;

    // 刷新下界面
    forceRunOnce(Widget::kOnlyThis);

    QWidget *widgetWindow = this->getWindow();
    if (widgetWindow == nullptr) return;

    if (parent == nullptr)
        parent = widgetWindow;

    // 对话框内部组件1：配置框
    WidgetDialog *widgetDialog = impl_->getWidgetDialog();

    if (widgetDialog == nullptr) {
        if (this->isImageWidget()) {
            features |= (int)WidgetFeatures::kSelectInputImage;
            features |= (int)WidgetFeatures::kSelectOutputImage;
        }
        else {
            features &= ~(int)WidgetFeatures::kSelectInputImage;
            features &= ~(int)WidgetFeatures::kSelectOutputImage;
        }

        widgetDialog = new WidgetDialog(this,
            newConfig,
            newContent,
            features,
            parent);

        std::shared_ptr<QWidget *> shared = std::make_shared<QWidget *>(widgetDialog);
        widgetWindow->setProperty(Impl::CAMERA_DIALOG_NAME, QVariant::fromValue(shared));
        QObject::connect(widgetDialog, &QObject::destroyed, [shared] {
            *shared = nullptr;
        });

        widgetDialog->setObjectName(Impl::CAMERA_DIALOG_NAME);
        if (suggestWidth != nullptr) {
            widgetDialog->resize(*suggestWidth, widgetDialog->height());
        }
    }
    else {
        if (widgetDialog->windowFlags().testFlag(Qt::Window)) {
            // Qt::Window 需要重新设一下，否则窗口不会置于原窗口之上 （qt的bug？）
            widgetDialog->setWindowFlag(Qt::Window, false);
            widgetDialog->setWindowFlag(Qt::Window, true);
        }

        if (widgetDialog->parentWidget() != parent) {
            auto flags = widgetDialog->windowFlags();
            widgetDialog->setParent(parent, flags);
            widgetDialog->QObject::setParent(parent);
            widgetDialog->setWindowFlags(flags);
        }
    }

    if (!impl_->configDialogForceHidden_) {
        if (!widgetDialog->windowFlags().testFlag(Qt::WindowType::Window)) {
            widgetDialog->setWindowFlag(Qt::WindowType::Dialog, true);
            widgetDialog->resize(impl_->configDialogSize_);
        }
        widgetDialog->show();
    }
}


WidgetUi *Widget::getWindow() const {
    return static_cast<WidgetUi *>(impl_->window_);
}
void Widget::setWindow(WidgetUi *widget) {
    impl_->window_ = static_cast<void *>(widget);
}


// 在配置对话框显示时运行函数
void Widget::Impl::runInConfigDialog(const std::function<void(ImageController *imageController)> &callback) {
    TlApplication::runInGuiThread([&] { // 界面操作：慢！
        auto grap = [&](QWidget *widgetDialog) {
            ImageController *imageController = widgetDialog->findChild<ImageController *>();
            if (imageController == nullptr)
                return;

            this->updateRun();
            callback(imageController);
        };


        if (!thiz_->isImageWidget())
            return;

        QWidget *widgetWindow = thiz_->getWindow();
        if (widgetWindow == nullptr)
            return;

        // 检查对话框是否存在
        //const char *CAMERA_DIALOG_NAME = "configureDialog";
        WidgetDialog *widgetDialog = dynamic_cast<WidgetDialog *>(widgetWindow->findChild<QDialog *>());
        if (widgetDialog == nullptr) {
            this->configDialogForceHidden_ = true;
            OnScopeExit onScopeExit([&] {
                this->configDialogForceHidden_ = false;
            });
            thiz_->showConfigDialog();
            widgetDialog = dynamic_cast<WidgetDialog *>(widgetWindow->findChild<QDialog *>());

            if (widgetDialog != nullptr) {
                this->configDialogSize_ = widgetDialog->size();
                widgetDialog->setWindowFlag(Qt::WindowType::Dialog, false);
                widgetDialog->resize(0, 0);
                widgetDialog->show();
                grap(widgetDialog);
                widgetDialog->hide();
            }
        }
        else if (widgetDialog->isHidden()) {
            if (widgetDialog->windowFlags().testFlag(Qt::WindowType::Window)) {
                this->configDialogSize_ = widgetDialog->size();
                widgetDialog->setWindowFlag(Qt::WindowType::Dialog, false);
                widgetDialog->resize(0, 0);
            }
            widgetDialog->show();
            grap(widgetDialog);
            widgetDialog->hide();
        }
        else {
            grap(widgetDialog);
        }
    }, true);
}

// 保存显示图片（isExactAsWindow: true, 窗口原样显示; isExactAsWindow, 调整到图片范围显示）
QImage Widget::saveToPixmap(bool isExactAsWindow, float zoom, const QSize &maxSize) {
    QImage image;

    impl_->runInConfigDialog([&](ImageController *imageController) {
        image = imageController->saveToPixmap(isExactAsWindow, zoom, maxSize);
    });
#if 0
    // 测试：保存到文件
    image.save("widget.png", "PNG");
#endif

    return image;
}

Snapshot Widget::saveToSnapshot(float zoom, const QSize &maxSize) {
    Snapshot snapshot;
    //  Widget 不支持抓为 Snapshot
#if 0
    impl_->runInConfigDialog([&](ImageController *imageController) {
        snapshot = imageController->saveToSnapshot(zoom, maxSize);
    });
#endif
    return snapshot;
}

// 获取输入的图像（在线程run函数中调用一次，TODO：多线程数据保护）
std::shared_ptr<Image> Widget::getInputImage() const {
    std::shared_ptr<Image> image = nullptr;
    //LOG_TRACE("this = {}, {}", this, this->customName());

    auto lock = hi_shared_lock(*this);
    // 从变量表获取图像
    //LOG_TRACE("this = {}", this);
    std::string imageVarName = this->getInputImageVar();

    if (!imageVarName.empty()) {
        auto task = this->task_.lock();
        const anypro::any &vImage = varGet(imageVarName);
        Image *rawImage = anypro::rawCastPointer<Image>(vImage);
        if (rawImage != nullptr) {
            image = rawImage->shared_from_this();
            //if (task)
            //    task->updateInputImage(image);
        }
    }

    if (image) LOG_DEBUG("this = {}, image = {}, {}", this, image, *image);
    else      LOG_DEBUG("this = {}, image = null", this);
    return image;
}
// 更新显示的图像（以及图像上附着层）
void Widget::updateOutputImage(const std::shared_ptr<Image> &image) {
    //即使空的也要设下去
    //if (!image) return;
    auto lock = hi_unique_lock(*this);
    auto task = task_.lock();
    if (task) {
        if (image) LOG_DEBUG("this = {}, image = {}, {}", this, image, *image);
        else      LOG_DEBUG("this = {}, image = null", this);
        task->datTable_->set("image", image);
        task->datTable_->set("hidden_output_image_", image);
    }
}

// 更新显示的图像（以及图像上附着层）
void Widget::updateOutputImage(const std::string &name, const std::shared_ptr<Image> &image) {
    //即使空的也要设下去
    //if (!image) return;
    auto lock = hi_unique_lock(*this);
    auto task = task_.lock();
    if (task) {
        if (image) LOG_DEBUG("image = {}", *image);
        else       LOG_DEBUG("image = null");
        task->datTable_->set(name, image);
        task->datTable_->set("hidden_output_image_", image);
        impl_->imageVariables_.insert(name);
    }
}


// 获取输入的图像的变量名
std::string Widget::getInputImageVar() const {
    if (this->selectInputImage_ != "[Previous Task]") {
        return this->selectInputImage_;
    }
    else {
        auto task = this->task_.lock();
        auto callerTask = this->callerTask_.lock();
        if (!callerTask) {
            // 尚未有前置任务调用，根据关系链获取第一个前置任务
            if (task->prevTasks_.size() > 0)
                callerTask = task->prevTasks_.front().lock();
        }

        if (callerTask && callerTask->widget_) {
            return fmt::format("{}.data.hidden_output_image_", callerTask->widget_->varPrefix());
        }
        else {
            return "";
        }
    }
}

// 获取输出的图像的变量名
std::string Widget::getOutputImageVar() const {
    if (this->selectOutputImage_ != "[Input Image]") {
        return this->selectOutputImage_;
    }
    else {
        return getInputImageVar();
    }
}


std::shared_ptr<Task> Widget::getTask()  const {
    return task_.lock();
}

/// 设定实例的用户名称
Result Widget::setCustomName(const std::string &customName) {
    // workaround: 有些组件工具的前缀标为 [X] 或 [TODO]，导致名字分段错误
    std::regex header("^\\s*\\[[^.\\]]*\\]");
    std::smatch result;

    std::string remainName = customName;
    if (std::regex_search(customName, result, header) && result.size() > 0) {
        remainName = customName.substr(result.begin()->length());
    }

    std::string notAllowedChars = ".[]{}\"\'";
    if (remainName.find_first_of(notAllowedChars) != std::string::npos) {
        return Result::error("{}", QObject::tr("Special characters not allowed: %1")
            .arg(QString::fromStdString(notAllowedChars)).toStdString()); // 特殊字符的名字不被允许
    }

    auto task = getTask();
    if (task) {
        auto project = task->getProject();
        auto scene = task->getScene();
        if (project && scene) {
            auto sharedScene = project->getSharedScene();
            auto sharedSceneId = project->objIdCreator_.getIdStr(sharedScene.get());

            std::vector<std::string> checkSceneIds;
            checkSceneIds.push_back(sharedSceneId);

            if (scene == sharedScene) {
                // 共享流程，确保和所有配方都不冲突
                auto scenes = hi_copy_locked(project->scenes_);
                for (const auto &scene : scenes) {
                    auto sceneId = project->objIdCreator_.getIdStr(scene.get());
                    checkSceneIds.push_back(sceneId);
                }
            }
            else {
                auto sceneId = project->objIdCreator_.getIdStr(task->getScene().get());
                checkSceneIds.push_back(sceneId);
            }

            for (const auto &checkSceneId : checkSceneIds) {
                // 确保和共享场景不冲突
                if (project->objIdCreator_.getObjAddr(checkSceneId, "task", customName).first != nullptr) {
                    return Result::error(QObject::tr("Duplicated widget name!").toStdString()); // 不能插入
                }
            }

            // 插入在所属场景中（可能为共享场景）
            auto sceneId = project->objIdCreator_.getIdStr(task->getScene().get());
            if (!project->objIdCreator_.setName(sceneId, customName, task.get()))
                return Result::error(QObject::tr("Duplicated widget name!").toStdString()); // 不能插入
        }
    }
    //auto varLock = hi_unique_lock(*this); // 不必加锁，DataProperty是线程安全的
    customName_ = customName;
    return Result::success();
}

/// 实例的用户名称
std::string Widget::customName() const {
    //auto varLock = hi_shared_lock(*this); // 不必加锁，DataProperty是线程安全的
    return customName_;
}

/// 附加类型的默认用户名称（详见additionalWidgetType_）
std::string Widget::makeSlaveCustomName() const {
    auto varLock = hi_shared_lock(*this);
    return fmt::format("{}({})", customName_, slaveWidgetType_);
}

// 实例名称
std::string Widget::instanceName(bool useSpace) const {
    auto varLock = hi_shared_lock(*this);
    if(impl_->instanceId_ >= 0)
        return fmt::format((useSpace ? "{} {}" : "{}{}"), (name_->empty() ? localName_ : name_), impl_->instanceId_);
    else
        return fmt::format("{}", (name_->empty() ? localName_ : name_));
}

// 实例本地化名称
std::string Widget::instanceLocalName(bool useSpace) const {
    auto varLock = hi_shared_lock(*this);
    if (impl_->instanceId_ >= 0)
        return fmt::format((useSpace ? "{} {}" : "{}{}"), (localName_->empty() ? name_ : localName_), impl_->instanceId_);
    else
        return fmt::format("{}", (localName_->empty() ? name_ : localName_));
}

// 实例id（本实例id为同类工具的递增序号，不同类型的工具可能重复，加上类型的，可以用instanceName代替）
int Widget::instanceId() const {
    auto varLock = hi_shared_lock(*this);
    return impl_->instanceId_;
}

// 变量前缀（固定的)
std::string Widget::varPrefix() const {
    auto task = this->getTask();
    if (task) {
        auto project = task->getProject();
        if (project) {
            return project->objIdCreator_.getIdStr(task.get());
        }
    }

    return "unknown." + instanceName();
}

// 变量前缀（经用户名称转换，可能变化）
std::string Widget::varHumanReadablePrefix() const {
    auto task = this->getTask();
    if (task) {
        auto flow = task->getFlow();
        if (flow)
            return flow->varHumanReadablePrefix() + "." + customName();
    }

    return "unknown." + customName();
}


WidgetFeatures Widget::defaultFeatures() {
    int features = //((int)WidgetFeatures::kSelectTasks
                  ((int)WidgetFeatures::kZoomButtons
                 | (int)WidgetFeatures::kRoiButtons
#ifndef NDEBUG
                 | (int)WidgetFeatures::kReloadScript
#endif
        );
    if (impl_->isImageWidget_) {
        features |= (int)WidgetFeatures::kSelectInputImage;
        features |= (int)WidgetFeatures::kSelectOutputImage;
    }

    return (WidgetFeatures)features;
}


nlohmann::json Widget::WidgetType::saveToJson() const {
    QString modulePath = QString::fromStdString(this->modulePath_);
    modulePath = QDir(modulePath).absolutePath();

    QString appDir = QApplication::applicationDirPath();
    if (!appDir.endsWith("/")) appDir = appDir + "/";

    if (modulePath.startsWith(appDir)) {
        // 和 exe 在同一目录内
        modulePath = "./" + modulePath.mid(appDir.size());
    }
    else {
        // 和 exe 在不同目录内
        QDir dir = getAppInstallPath();
        modulePath = dir.relativeFilePath(modulePath);
    }

    LOG_INFO("QApplication::applicationDirPath() = {}", QApplication::applicationDirPath());
    LOG_INFO("modulePath = {}", modulePath);

    return {
        {"name", this->name_},
        { "modulePath", modulePath.toStdString() },
        { "moduleType", (int)this->moduleType_ }
    };
}

Widget::WidgetType Widget::WidgetType::loadFromJson(const nlohmann::json &json) {
    QString modulePath = QString::fromStdString((std::string)json.at("modulePath"));

    auto getFullModulePath = [](const QString &modulePath) -> QString {
        if (modulePath.startsWith("./")) {
            // 先尝试exe相对目录（和 exe 在同一目录内）
            QDir appDir = QApplication::applicationDirPath();
            QString fullPath = QDir::cleanPath(appDir.absoluteFilePath(modulePath));


            LOG_INFO("{}, {}, {}, {}",
                fullPath,
                QDir::toNativeSeparators(fullPath),
                QFile(fullPath).exists(),
                QFile(QDir::toNativeSeparators(fullPath)).exists()
            );

            // 如果不存在，尝试检查“安装目录”
            if (QFile(fullPath).exists()) {
                return fullPath;
            }
            else {
                QDir dir = getAppInstallPath();
                fullPath = QDir::QDir::cleanPath(dir.absoluteFilePath(modulePath));
                if (QFile(fullPath).exists()) {
                    return fullPath;
                }
            }
        }
        else {
            // 先尝试检查“安装目录”
            QDir dir = getAppInstallPath();
            QString fullPath = QDir::cleanPath(dir.absoluteFilePath(modulePath));

            // 如果不存在，尝试检查“exe目录”
            if (QFile(fullPath).exists()) {
                return fullPath;
            }
            else {
                QDir appDir = QApplication::applicationDirPath();
                fullPath = QDir::cleanPath(appDir.absoluteFilePath(modulePath));
                if (QFile(fullPath).exists()) {
                    return fullPath;
                }
            }
        }
        return "";
    };

    QString fullModulePath = getFullModulePath(modulePath);
    if (fullModulePath.isEmpty()) {
        QString debugExt = "_d.dll";
        QString releaseExt = ".dll";
#ifdef NDEBUG
        if (modulePath.endsWith(debugExt)) {
            QString releaseModulePath = modulePath.left(modulePath.size() - debugExt.size()) + releaseExt;
            fullModulePath = getFullModulePath(releaseModulePath);
        }
#else
        if (!modulePath.endsWith(debugExt) && modulePath.endsWith(releaseExt)) {
            QString debugModulePath = modulePath.left(modulePath.size() - releaseExt.size()) + debugExt;
            fullModulePath = getFullModulePath(debugModulePath);
        }
#endif
    }

    if (fullModulePath.isEmpty()) {
        throw std::runtime_error(fmt::format("{} not exists", modulePath));
    }

    WidgetType widgetType = {
        (std::string)json.at("name"),
        fullModulePath.toStdString(),
        (ModuleType)json.at("moduleType")
    };

    return widgetType;
}


// 数据转存json对象
nlohmann::json Widget::saveToJson() const {

    auto &objIdCreator = this->task_.lock()->getProject()->objIdCreator_;

    nlohmann::json json = {
        {"id", objIdCreator.getIdStr(this)},
        {"widgetType", widgetType_.saveToJson()},
        {"name", Widget::name_},
        {"logo", Widget::logo_},
        {"order", Widget::order_},
        {"isOsdLabelVisible_", Widget::isOsdLabelVisible_.getValue()},
        {"isExcludeVariable_", Widget::isExcludeVariable_.getValue()},
    };
    // 保存不显示图层
    std::vector<std::string> hiddenLayers;
    for (const auto &layer : Widget::hiddenLayers_) {
        hiddenLayers.push_back(layer);
    }
    json["hiddenLayers_"] = hiddenLayers;

    json["config"] = VarTable::saveToJson(*cfgTable_);
    return json;
}

///> 数据导出到文件
Result Widget::exportToFile(const std::string &path) {
    QString qPath = QString::fromStdString(path);
    if (qPath.isEmpty()) {
        QWidget *window = impl_->getWidgetDialog();
        if(window == nullptr)
            window = this->getWindow();
        if(window == nullptr)
            window = TlApplication::mainWindow();

        const QFileInfo fileInfo(QString::fromStdString(Project::current()->filePath_));
        const QString savePath = fileInfo.absolutePath() + "/" + fileInfo.completeBaseName() + "-" + QString::fromStdString(this->customName()) + ".tlc";
        qPath = QFileDialog::getSaveFileName(window, WidgetDialog::tr("Save widget configuration"), savePath, WidgetDialog::tr("Saved File(*.tlc)"));
        if (qPath.isEmpty()) {
            return Result();    // 用户取消，返回未初始化值
        }
    }

    nlohmann::json json;
    json["type"] = "widget_conifg";
    json["config"] = this->saveToJson();
    const std::string &widgetConfig = json.dump(4);
    const QString &text = QString::fromStdString(widgetConfig);
    Result result = writeTextFile(qPath, text, false, nullptr);
    return result;
}

Result Widget::importFromFile(const std::string &path) {
    QString qPath = QString::fromStdString(path);
    if (qPath.isEmpty()) {
        QWidget *window = impl_->getWidgetDialog();
        if (window == nullptr)
            window = this->getWindow();
        if (window == nullptr)
            window = TlApplication::mainWindow();

        const QFileInfo fileInfo(QString::fromStdString(Project::current()->filePath_));
        const QString openPath = fileInfo.absolutePath() + "/" + fileInfo.completeBaseName() + "-" + QString::fromStdString(this->customName()) + ".tlc";
        qPath = QFileDialog::getOpenFileName(window, WidgetDialog::tr("Load widget configuration"), openPath, WidgetDialog::tr("Load File(*.tlc)"));
        if (qPath.isEmpty()) {
            return Result();    // 用户取消，返回未初始化值
            //return Result::error(tr("no file selected").toStdString());
        }
    }

    // 读取配置文件
    auto configResult = readTextFile(qPath);
    if (!configResult.result_) {
        return configResult.result_;
    }

    // 获取project对象
    nlohmann::json json;
    try {
        json = nlohmann::json::parse(configResult.object_.toStdString());

        if (!json.contains("type")) {
            return Result::error(WidgetDialog::tr("type error").toStdString());
        }
        if (!User::assertAuthorized("edit_flow")) return Result::error("unauthorized");

        std::string type = json.at("type");
        if (type != "widget_conifg")
            return Result::error(WidgetDialog::tr("type error").toStdString());

        if (!json.contains("config"))
            return Result::error(WidgetDialog::tr("no configuration").toStdString());

        nlohmann::json jsConfig = json.at("config");
        if (!jsConfig.contains("widgetType"))
            return Result::error(WidgetDialog::tr("widgetType not match").toStdString());
        const auto &jsWidgetType = jsConfig.at("widgetType");

        const auto &oldWidgetType = this->widgetType_.saveToJson();

        auto trimPath = [](std::string path) {
            if (strStartWith(path, "./"))
                return path.substr(2);
            else
                return path;
        };

        if (!jsWidgetType.contains("modulePath")
            || !jsWidgetType.contains("moduleType")
            || !jsWidgetType.contains("name")
            || trimPath(jsWidgetType["modulePath"]) != trimPath(oldWidgetType["modulePath"])
            || jsWidgetType["moduleType"] != oldWidgetType["moduleType"]
            || jsWidgetType["name"] != oldWidgetType["name"]) {

            LOG_ERROR("modulePath exists = {}", jsWidgetType.contains("modulePath"));
            LOG_ERROR("moduleType exists = {}", jsWidgetType.contains("moduleType"));
            LOG_ERROR("name exists = {}", jsWidgetType.contains("name"));
            LOG_ERROR("modulePath = {}", jsWidgetType["modulePath"].dump());
            LOG_ERROR("moduleType = {}", jsWidgetType["moduleType"].dump());
            LOG_ERROR("name = {}", jsWidgetType["name"].dump());
            LOG_ERROR("modulePath = {}", oldWidgetType["modulePath"].dump());
            LOG_ERROR("moduleType = {}", oldWidgetType["moduleType"].dump());
            LOG_ERROR("name = {}", oldWidgetType["name"].dump());

            return Result::error(WidgetDialog::tr("widgetType not match").toStdString());
        }

        // 加载之前，删除不需要的选项
        jsConfig.erase("id");
        jsConfig.erase("logo");
        jsConfig.erase("name");
        jsConfig.erase("order");
        jsConfig.erase("widgetType");
        jsConfig["config"].erase("comment_");
        jsConfig["config"].erase("customName_");
        LOG_INFO("jsonConfig = {}", jsConfig.dump(4));
        this->loadFromJson(jsConfig);
        this->forceRunOnceEx(Widget::kOnlyThis);

    }
    catch (const nlohmann::json::exception &ex) {
        return Result::error("{}", ex.what());
    }
    catch (const std::exception &ex) {
        return Result::error("{}", ex.what());
    }

    return Result::success();
}

// 数据由json重建
void Widget::loadFromJson(const nlohmann::json &json) {

    std::shared_ptr<Project> project;
    auto task = this->task_.lock();
    if (task) project = task->getProject();
    if (project && json.contains("id")) {
        const auto &jsId = json.at("id");
        if (jsId.is_string()) {
            const std::string &id = jsId;
            project->objIdCreator_.setIdStr(id, this);
        }
    }

    if (json.contains("widgetType")) {
        const nlohmann::json &jsWidgetType = json.at("widgetType");
        WidgetType widgetType = WidgetType::loadFromJson(jsWidgetType);

        if (this->widgetType_.moduleType_ == ModuleType::kInternalModule) {
            WindowlessWidget *windowlessWidget = dynamic_cast<WindowlessWidget *>(this);
            windowlessWidget->targetWidgetType_ = widgetType;
        }
        else
            this->widgetType_ = widgetType;
    }

    if (json.contains("isOsdLabelVisible_")) {
        const nlohmann::json &isOsdLabelVisible = json.at("isOsdLabelVisible_");
        this->isOsdLabelVisible_ = isOsdLabelVisible;
    }
    if (json.contains("isExcludeVariable_")) {
        const nlohmann::json &isExcludeVariable = json.at("isExcludeVariable_");
        this->isExcludeVariable_ = isExcludeVariable;
    }

    // 工具图像面板上不显示的图层
    if (json.contains("hiddenLayers_")) {
        const nlohmann::json &hiddenLayers = json.at("hiddenLayers_");
        if (hiddenLayers.is_array()) {
            for (const auto &layer : hiddenLayers) {
                this->hiddenLayers_.add(layer);
            }
        }
    }

    {
        OnScopeExit onScopeExit0 = roiAttitudes_->scopedDisableChangedEvent();
        OnScopeExit onScopeExit1 = rois0_.scopedDisableChangedEvent();
        if (json.contains("config")) {
            const nlohmann::json &jsCfgTable = json.at("config");
            LOG_DEBUG("jsCfgTable = {}", jsCfgTable.dump());
            VarTable::loadFromJson(*cfgTable_, jsCfgTable);
            //if (jsCfgTable.contains("colorCache_")) {
            //    const nlohmann::json &jsColorCache = jsCfgTable.at("colorCache_");
            //    anypro::any colorCache = &impl_->colorCache_->cache_;
            //    varGetOp(&impl_->colorCache_->cache_)->fromJson(colorCache, jsColorCache);
            //}
        }

        for (const std::shared_ptr<Roi> &roi : rois0_) {
            roi->widget_ = this->shared_from_this();
            roi->isExtByAttitude_ = true;
        }

        for (const std::shared_ptr<Roi> &roi : labelAreas_) {
            roi->widget_ = this->shared_from_this();
            roi->isExtByAttitude_ = false;
        }
    }
    if (rois0_.size() > 0)
        rois0_.triggerEvent(BindingData::kReset, nullptr, Widget::kFromDefault);
    if(roiAttitudes_->size() > 0)
        roiAttitudes_->triggerEvent(BindingData::kReset);

    this->updateRois(Widget::kFromDefault);

    if (spdlog::get_level_fast() <= spdlog::level::debug) {
        for (const std::shared_ptr<Roi> &roi0 : rois0_) {
            const auto &op = varGetOp(roi0);
            auto json = op->toJson(roi0);
            LOG_DEBUG("roi0 = {}", json.dump());
        }
    }
}


///< 获取要保存的变量名
std::set<std::string> Widget::getPersistVarNames() const {
    return impl_->persistVariables_;
}

// 设定数据表里需要持久化的变量
void Widget::setPersist(const std::string &varName) {
    impl_->persistVariables_.insert(varName);
}

// 设定数据表里需要持久化的变量
void Widget::setPersist(const std::initializer_list<std::string> &varNames) {
    for (const std::string &varName : varNames) {
        impl_->persistVariables_.insert(varName);
    }
}

// 保存数据表里需要持久化的变量
void Widget::savePersist() {
    auto task = this->getTask();
    auto project = (task ? task->getProject() : nullptr);
    if (project) {
        project->savePersist();
    }
}

// 更新姿态变量
void Widget::Impl::updateAttitude() {
    // 获取所有的姿态变量
    auto copyAttitude = [&] {
        std::shared_ptr<std::vector<std::shared_ptr<Attitude>>> attitudeList;  // 按照自然获取顺序
        std::set<Attitude *> attitudeSet;      // 去重

        auto insertAttitude = [&](Attitude *originalPtr, std::shared_ptr<Attitude> attitude) {
            LOG_DEBUG("originalPtr = {}", originalPtr);
            if (originalPtr != nullptr) {
                if (originalPtr && attitudeSet.insert(originalPtr).second) {
                    attitudeList->push_back(attitude);
                }
            }
        };


        auto insertAttitudeVar = [&](const anypro::any &varAttitude) {
#if 0
            try {
                // 尽量用shared_ptr转换，比较快
                std::shared_ptr<Attitude> attitude = anypro::parameter_cast<std::shared_ptr<Attitude>>(varAttitude);
                insertAttitude(attitude.get(), attitude);
            }
            catch (const anypro::bad_any_cast &ex) {
                (void)ex;
                // 退而求其次，按值转换
                try {
                    Attitude *attitude = anypro::parameter_cast<Attitude *>(varAttitude);
                    if (attitude) {
                        insertAttitude(attitude, std::make_shared<Attitude>(*attitude));
                    }
                }
                catch (const anypro::bad_any_cast &ex) {
                    (void)ex;
                }
            }
#else
            //按值转换
            try {
                Attitude *attitude = anypro::parameter_cast<Attitude *>(varAttitude);
                if (attitude) {
                    insertAttitude(attitude, std::make_shared<Attitude>(*attitude));
                }
            }
            catch (const anypro::bad_any_cast &ex) {
                (void)ex;
            }
#endif
        };

        // 判断变量是否已经在数组之中
        std::set<std::string> arrayNames;
        auto varIsInArray = [&](const std::string &fullName) {
            auto pos = fullName.find_last_of(".[");
            const std::string &varName = (pos == std::string::npos ? fullName : fullName.substr(0, pos));
            return arrayNames.find(varName) != arrayNames.end();
        };

        // 先处理数组变量
        VStrSet roiAttitudes = hi_copy_locked(*thiz_->roiAttitudes_);
        if (roiAttitudes.size() > 0) {
            // 有绑定姿态变量
            attitudeList = std::make_shared<std::vector<std::shared_ptr<Attitude>>>();

            for (const std::string &varName : roiAttitudes) {
                // 获取变量对应的显示数据
                LOG_DEBUG("varName = {}", varName);

                // 检测数组变量
                const std::string &varArrayName = varIsArray(varName);
                if (!varArrayName.empty()) {
                    // 数组变量
                    LOG_DEBUG("found array = {}", varArrayName);
                    arrayNames.insert(varArrayName);
                    const anypro::any &varSelectedArray = varGet(varArrayName);

                    const auto &op = varGetOp(varSelectedArray);
                    if (op && op->toVarList) {
                        // 转成特定vector数组
                        const std::vector<anypro::any> &anyArr = op->toVarList(varSelectedArray);
                        for (const anypro::any &element : anyArr) {
                            insertAttitudeVar(element);
                            //if (attitudeList.size() >= maxCount) return attitudeList;
                        }
                    }
                }
            }

            // 处理非数组变量
            for (const std::string &varName : roiAttitudes) {
                const std::string &varArrayName = varIsArray(varName);
                if (varArrayName.empty()) {
                    // 非数组变量
                    if (!varIsInArray(varName)) {
                        const anypro::any &varSelected = varGet(varName);
                        insertAttitudeVar(varSelected);
                        //if (attitudeList.size() >= maxCount) return attitudeList;
                    }
                }
            }

            // 特别的：有绑定姿态变量，但是没有获取到姿态
            // 这种场景下，如果对于配置模式，需要特别处理，创建一个姿态用于配置。。。
            if (attitudeList->size() == 0) {
                // TODO：创建一个姿态用于配置。。。
                //std::shared_ptr<Attitude> attitude = std::make_shared<Attitude>();
                //attitude->center_ = cv::Point2f(thiz_->imageSize_->width() / 2, thiz_->imageSize_->height() / 2);
                //attitudeList->push_back(attitude);
            }

        }

        //LOG_DEBUG("attitudeList.size() = {}", attitudeList.size());
        return attitudeList;
    };

    hi_unique_lock(*thiz_, [&] {
        attitudeList_ = copyAttitude();
        LOG_DEBUG("this = {}, {},  attitudeList_.size() = {}", thiz_, thiz_->name_, (attitudeList_ ? attitudeList_->size() : 0));

        if (attitudeList_ != nullptr) {
            for (const std::shared_ptr<Attitude> &p : *attitudeList_) {
                LOG_DEBUG("attitudeList_ = {}", *p);
            }
        }
        else {
            LOG_DEBUG("attitudeList_ is nullptr");
        }
    });
}


// 获取参考姿态变量
Widget::RefAttitudes Widget::Impl::getAttitudes() const {
    auto lock = hi_shared_lock(*thiz_);
    if (attitudeList_)
        return RefAttitudes{ true, *attitudeList_ };
    else
        return RefAttitudes{ false, {} };
}

Widget::RefAttitudes Widget::Impl::getAttitude0() const {
    auto lock = hi_shared_lock(*thiz_);
    if (attitudeList_) {
        if (attitudeList_->size() > 0)
            return RefAttitudes{ true, { attitudeList_->front() } };
        else
            return RefAttitudes{ true, {} };
    }
    else {
        return RefAttitudes{ false, {} };
    }
}


Widget::RefAttitudes Widget::getAttitudes() const {
    return impl_->getAttitudes();
}

// 是否有参考姿态变量
bool Widget::hasAttitudes() const {
    const auto &res = impl_->getAttitude0();
    return res.hasRefVar_;
}

// 是否有参考姿态变量，并且姿态数组为空
bool Widget::hasEmptyAttitudes() const {
    const auto &res = impl_->getAttitude0();
    return res.hasRefVar_ && res.attitudes_.empty();
}

// 获取从一个姿态视角所观察到的所有Roi区域（包含引用的）
static std::vector<std::shared_ptr<Roi>> getExtRoiByAttitude(
    const std::vector<std::shared_ptr<Roi>> &rois,
    const Attitude &attitude,
    const Widget::RefAttitudes &attitudes) {

    if (!attitudes.hasRefVar_) {
        // 没有参考的姿态变量，无法转换
        return rois;
    }

    // 根据姿态转换出新的Roi区域
    std::vector<std::shared_ptr<Roi>> ret;
    for (const std::shared_ptr<Roi> &roi : rois) {
        if (roi->roi0_.lock() == roi) {
            // 配置roi，就不用通过姿态转成数组了
            LOG_WARN("use roi0 here {}, may not you want", roi);
            ret.push_back(roi);
            continue;
        }

        const std::shared_ptr<Attitude> &attitude0 = attitudes.attitudes_.front();
        // 转成相对于姿态的坐标
#if 0
        std::shared_ptr<Roi> roi0 = roi->imageToAttitude(attitude0.get());
        roi0->detachAttitude(&attitude);
        roi0->roi0_ = roi->roi0_;
        ret.push_back(roi0);
#else
        std::shared_ptr<Roi> roi0 = roi->roi0_.lock();
        std::shared_ptr<Roi> roi1 = roi0->attitudeToImage(&attitude);
        roi1->roi0_ = roi->roi0_;
        ret.push_back(roi1);
#endif
    }

    return ret;
}

// 获取姿态转换的Roi区域
static void getRoisGroups(
    std::vector<RoiGroup> &roiGroups,
    const VList<std::shared_ptr<Roi>> &rois_) {

    std::vector<std::shared_ptr<Roi>> rois;
    hi_shared_lock(rois_, [&] {
        rois = std::vector<std::shared_ptr<Roi>>(rois_.begin(), rois_.end());
    });

    if (rois.size() == 0)
        return;

    auto widget = rois.front()->widget_.lock();

    if (widget != nullptr) {
        const Widget::RefAttitudes &attitudes = widget->getAttitudes();
        if (attitudes.hasRefVar_) {
            for (const auto &attitude : attitudes.attitudes_) {
                const auto &extRois = getExtRoiByAttitude(rois, *attitude, attitudes);
                roiGroups.emplace_back();
                RoiGroup &roiGroup = roiGroups.back();
                roiGroup.rois_.insert(roiGroup.rois_.end(), extRois.begin(), extRois.end());
                roiGroup.attitude_ = attitude;
            }
            return;
        }
    }

    // 没有绑定姿态变量，
    roiGroups.emplace_back();
    RoiGroup &roiGroup = roiGroups.back();
    roiGroup.rois_.insert(roiGroup.rois_.end(), rois.begin(), rois.end());
    roiGroup.attitude_ = nullptr;
}

// 获取所有Roi区域（包含引用的）
std::vector<std::shared_ptr<Roi>> Widget::getAllRois() const {
    auto isNormalRoi = [](const Roi *roi) {
        return (roi->roiCategory_ == Roi::kImageArea);
    };

    // roi区域列表
    std::vector<std::shared_ptr<Roi>> rois;
    std::set<Roi *> roiSet; //去重

    // 本组件roi
    hi_shared_lock(rois_, [&] {
        for (const auto &roi : rois_) {
            if (isNormalRoi(roi.get()))
                rois.push_back(roi);
        }
    });

    // 绑定的roi
    hi_shared_lock(refRois_, [&] {
        for (const auto &roi : refRois_) {
            if (isNormalRoi(roi.get()))
                rois.push_back(roi);
        }
    });

    return rois;
}


// 获取姿态转换的Roi区域（包含引用的）
std::vector<RoiGroup> Widget::getRoiGroups() const {
    std::vector<RoiGroup> roiGroups;
    ::getRoisGroups(roiGroups, rois_);
    ::getRoisGroups(roiGroups, refRois_);
    return roiGroups;
}

// 获取所有标签区域
std::vector<std::shared_ptr<Roi>> Widget::getAllLabelAreas() const {
    return { labelAreas_.begin(), labelAreas_.end() };
}

// 根据 refRoiVars_ 生成 refRois_
void Widget::updateRefRois() {
    VList<std::shared_ptr<Roi>> refRos;
    const LayerTool::LayerTools &layerTools = LayerTool::listByVarName(this->refRoiVars_);
    for (const std::shared_ptr<LayerTool> &layerTool : layerTools) {
        const std::shared_ptr<Roi> &roi = std::dynamic_pointer_cast<Roi>(layerTool);
        if (roi) {
            refRos.push(roi);
        }
    }

    hi_unique_lock(this->refRois_, [&] { this->refRois_ = refRos; });
    LOG_DEBUG("refRois_.size() = {}", refRois_.size());
    this->refRois_.triggerEvent(BindingData::kReset);
}


void Widget::updateRoi0(const std::shared_ptr<Roi> &roi) {
    LOG_TRACE("widget = {}", this);
    impl_->updateRoi0(roi);
}

void Widget::updateRois0(UpdateSource updateSource) {
    LOG_TRACE("widget = {}", this);
    //impl_->updateAttitudeOsd();
    impl_->updateRois0(updateSource);
}

void Widget::updateRois(UpdateSource updateSource) {
    LOG_TRACE("widget = {}", this);
    //impl_->updateAttitudeOsd();
    impl_->updateRois(updateSource);
}

// 根据 roiAttitudes_，更新姿态变量
void Widget::updateAttitude() {
    LOG_TRACE("widget = {}", this);
    impl_->updateAttitude();
}

// 根据 roiAttitudes_，更新显示的姿态
void Widget::updateAttitudeOsd() {
    LOG_TRACE("widget = {}", this);
    impl_->updateAttitudeOsd();
}


// 检查roi配置是否合规
Result Widget::Impl::checkRoiSpecs() {
    auto varLock = hi_shared_lock(*thiz_);

    if (roiSpecsMap_.size() == 0) {
        return Result::success(); // 无规格要求
    }

    std::map<std::string, size_t> counts;
    for (const auto &item : roiSpecsMap_) {
        counts[item.first] = 0;
    }
    for (const std::shared_ptr<Roi> &roi : thiz_->rois0_) {
        auto found = counts.find(roi->roiType_);
        if (found == counts.end()) {
            found = counts.insert({ roi->roiType_, 0 }).first;
        }
        ++(found->second);
    }

    for (const auto &item : counts) {
        const std::string &roiType = item.first;
        size_t count = item.second;

        // 检查roi规格是否存在
        auto found = roiSpecsMap_.find(roiType);
        if (found == roiSpecsMap_.end())
            return Result::error(QObject::tr("no roi spec").toStdString());

        // 检查数量是否满足要求
        if (!(found->second.minNum_ <= count && count <= found->second.maxNum_))
            return Result::error(QObject::tr("roi count out of range").toStdString());
    }

    return Result::success();
}

std::shared_ptr<Roi> Widget::Impl::getRoi0(const std::shared_ptr<Roi> &roi, const std::shared_ptr<Attitude> &attitude) {
    OnScopeExit onScopeExit = roi->scopedDisableChangedEvent();
    std::shared_ptr<Roi> oldRoi0 = roi->roi0_.lock();
    std::shared_ptr<Roi> roi0 = roi->imageToAttitude(attitude.get());
    if (!oldRoi0) {
        // 使用新的roi0
        roi0->roi0_ = roi0;
        roi->roi0_ = roi0;
        return roi0;
    }
    else {
        std::string oldUuid = oldRoi0->uuid_;
        oldRoi0->copyFrom(*roi0);
        oldRoi0->uuid_ = oldUuid;
        return oldRoi0;
    }
}

void Widget::Impl::updateRoi0(const std::shared_ptr<Roi> &roi) {

    std::shared_ptr<Attitude> attitude = nullptr;
    const auto &attitudes = this->getAttitude0();
    if (attitudes.hasRefVar_ && attitudes.attitudes_.size() > 0)
        attitude = attitudes.attitudes_.front(); // 默认位置0
    if (!attitude)
        attitude = std::make_shared<Attitude>(); // 相对于原点的

    getRoi0(roi, attitude);
}


void Widget::Impl::updateRois0(UpdateSource updateSource) {

    LOG_TRACE("widget = {}", thiz_);
    // 更新rois0时，不要刷新rois
    OnScopeExit onScopeExit = thiz_->rois_.scopedDisableChangedEvent();

    std::shared_ptr<Attitude> attitude = nullptr;
    const auto &attitudes = this->getAttitude0();
    if (attitudes.hasRefVar_ && attitudes.attitudes_.size() > 0)
        attitude = attitudes.attitudes_.front(); // 默认位置0
    if (!attitude)
        attitude = std::make_shared<Attitude>(); // 相对于原点的

    // 更新所有roi的偏移
    VList<std::shared_ptr<Roi>> rois = hi_copy_locked(thiz_->rois_);

    VList<std::shared_ptr<Roi>> rois0;
    for (const std::shared_ptr<Roi> &roi : rois) {
        if (spdlog::get_level_fast() <= spdlog::level::debug) {
            const auto &op = varGetOp(roi);
            auto json = op->toJson(roi);
            LOG_DEBUG("roi = {}", json.dump());
        }

        auto roi0 = getRoi0(roi, attitude);
        rois0.push_back(roi0);

        if (spdlog::get_level_fast() <= spdlog::level::debug) {
            const auto &op = varGetOp(roi0);
            auto json = op->toJson(roi0);
            LOG_DEBUG("roi0 = {}", json.dump());
        }
    }

    hi_unique_lock(*thiz_, [&]{ thiz_->rois0_ = rois0; });
    thiz_->rois0_.triggerEvent(BindingData::kReset, nullptr, updateSource);
}

void Widget::Impl::updateRois(UpdateSource updateSource) {
    LOG_TRACE("widget = {}", thiz_);

    // 更新rois时，不要刷新rois0
    OnScopeExit onScopeExit = thiz_->rois0_.scopedDisableChangedEvent();

    std::shared_ptr<Attitude> attitude = nullptr;
    const auto &attitudes = this->getAttitude0();
    if (attitudes.hasRefVar_ && attitudes.attitudes_.size() > 0)
        attitude = attitudes.attitudes_.front(); // 默认位置0
    if (!attitude)
        attitude = std::make_shared<Attitude>(); // 相对于原点的

    // 更新 rois
    VList<std::shared_ptr<Roi>> rois0 = hi_copy_locked(thiz_->rois0_);

    VList<std::shared_ptr<Roi>> rois;
    VList<std::shared_ptr<Attitude>> roiAttitudes;
    for (const std::shared_ptr<Roi> &roi0 : rois0) {
        if (spdlog::get_level_fast() <= spdlog::level::debug) {
            const auto &op = varGetOp(roi0);
            auto json = op->toJson(roi0);
            LOG_DEBUG("roi0 = {}", json.dump());
        }

        std::shared_ptr<Roi> roi = roi0->attitudeToImage(attitude.get());
        roi->roi0_ = std::weak_ptr<Roi>(roi0);
        rois.push_back(roi);

        auto attitude = std::make_shared<Attitude>(roi->getAttitude());
        roiAttitudes.push_back(attitude);

        if (spdlog::get_level_fast() <= spdlog::level::debug) {
            const auto &op = varGetOp(roi);
            auto json0 = op->toJson(roi0);
            auto json = op->toJson(roi);
            LOG_DEBUG("roi0, = {}, roix = {}, attitude = {}", json0.dump(), json.dump(), *attitude);
        }
    }

    hi_unique_lock(thiz_->rois_, [&] {thiz_->rois_ = rois; });
    hi_unique_lock(this->roiAttitudes_, [&] {this->roiAttitudes_ = roiAttitudes; });
    thiz_->rois_.triggerChanged("run_update", updateSource);
}

void Widget::Impl::updateAttitudeOsd() {
#if 0 // 移到ImageController
    // 自动加入姿态变量
    const std::string &layerName = QObject::tr("attitude").toStdString();
    bool removed = thiz_->osdsEx_.remove(layerName);
    const Widget::RefAttitudes &attitudes = this->getAttitudes();
    LOG_DEBUG("this = {}, attitudes.size() = {}, {}", thiz_, attitudes.hasRefVar_, attitudes.attitudes_.size());

    bool isFirst = true;
    if (attitudes.hasRefVar_) {
        for (const auto &attitude : attitudes.attitudes_) {
            if (attitude != nullptr) {
                std::shared_ptr<Osd> osd = Osd::convertFrom(attitude);
                if (osd) {
                    osd->isFirstInArray_ = isFirst;
                    thiz_->osdsEx_.insert({ layerName, osd });
                    isFirst = false;
                }
            }
        }
    }

    if (!removed && (!attitudes.hasRefVar_ || attitudes.attitudes_.size() == 0)) {
        // 如果既没有删除，也没有增加，可能漏发更新事件给界面，再发一次
        thiz_->osdsEx_.triggerChanged();
    }
#endif
}

// 获取随机颜色管理器的颜色缓存
std::shared_ptr<ColorCache> Widget::getColorCache() {
    return impl_->colorCache_;
}

// 判断两个组件是否为关联组件
bool Widget::isAssociatedWidgets(const Widget &w0, const Widget &w1) {
    const std::shared_ptr<Task> &t0 = w0.getTask();
    const std::shared_ptr<Task> &t1 = w1.getTask();
    if (t0 != nullptr && t1 != nullptr)
        return Task::isAssociatedTasks(*t0, *t1);
    else
        return false;
}

struct WidgetUseScriptCount {
    hi_mutex mutex_{ LOC };
    std::map<std::string, size_t> counts_;
};

// 通知系统将会用到的脚本引擎数量（便于优化）
void Widget::useScript(const std::string &widgetName, size_t count) {
    WidgetUseScriptCount &widgetUseScriptCount = singleton<WidgetUseScriptCount>();
    auto lock = hi_unique_lock(widgetUseScriptCount.mutex_);
    widgetUseScriptCount.counts_[widgetName] = count;
}

// 通知系统将会用到的脚本引擎数量（便于优化）
size_t Widget::useScript(const std::string &widgetName) {
    WidgetUseScriptCount &widgetUseScriptCount = singleton<WidgetUseScriptCount>();
    auto lock = hi_shared_lock(widgetUseScriptCount.mutex_);
    auto found = widgetUseScriptCount.counts_.find(widgetName);
    if (found == widgetUseScriptCount.counts_.end())
        return 0;
    else
        return found->second;
}

void Widget::registerWidget(const char *name, const NewWidget &newWidget) {
    TlModule::registerWidgetType(name, newWidget);
}

// 是否为用于处理图像的组件
void Widget::setImageWidget(bool on) {
    impl_->isImageWidget_ = on;
    auto task = task_.lock();

    // 注意 roiAttitudes_ 和 impl_->roiAttitudes_ 是不同的
    //  roiAttitudes_        roi绑定的姿态变量
    //  impl_->roiAttitudes_ 当前rois的当前姿态

    if (on) {
        cfgTable_->set("selectImage", &selectInputImage_);
        cfgTable_->set("outputImage", &selectOutputImage_);
        cfgTable_->set("rois0", &rois0_);
        cfgTable_->set("roiAttitudes_", &roiAttitudes_);
        cfgTable_->set("refRois", &refRoiVars_);
        cfgTable_->set("labels", &labelAreas_);
        if (task) {
            task->datTable_->set("rois", &rois_);
            task->datTable_->set("osds", &osds_);
            //osdsEx_用来显示任意可视对象，不放入变量表
            //task->datTable_->set("exOsds", &osdsEx_);
            task->datTable_->set("roiAttitudes", &impl_->roiAttitudes_);
        }
    }
    else {
        cfgTable_->remove("selectImage");
        cfgTable_->remove("outputImage");
        cfgTable_->remove("rois0");
        cfgTable_->remove("roiAttitudes_");
        cfgTable_->remove("refRois");
        cfgTable_->remove("labels");
        if (task) {
            task->datTable_->remove("rois");
            task->datTable_->remove("osds");
            task->datTable_->remove("exOsds");
            task->datTable_->remove("roiAttitudes");
        }
    }
}

// 设定是否处理图像组件
bool Widget::isImageWidget() {
    return impl_->isImageWidget_;
}


// 利用roi抠图
// 获取roi和其选择区域的图像信息
// 返回的roiImage和roiRect，为roi区域的最小外接矩形（但是不包括图片外区域）
bool Widget::getRoiImage(const Image &image,   // 输入：图像
                         const Roi &roi,       // 输入：roi区域列表
                         Image &roiImage,      // 输出：裁剪后的区域
                         cv::Rect2f &roiRect,  // 输出：roi区域的最小外接矩形（不包括原图片外区域）
                         bool tryInPlace       // 输入：true 输出图像尽量在原图上构建; false 不影响原图
) {
    // TODO：带角度的ROI

    // 全图大小
    cv::Mat mat = image.image_.get();
    cv::Rect2f imageRect = cv::Rect{ {}, mat.size() };

    // 获取roi裁剪区域的位置
    const cv::Rect2f &rect = roi.minAreaRect().boundingRect2f();
    // 重叠区域
    cv::Rect2f intersection = imageRect & rect;
    if (intersection.width > 0 || intersection.height > 0) {
        roiRect = (cv::Rect)intersection;
        // 获取roi裁剪区域的图像
        cv::Mat croppedImage = cvGetCroppedImage(mat, roiRect, false, cv::Scalar(0, 0, 0, 0), tryInPlace);
        roiImage.image_ = croppedImage;
        // TODO：设定新的抠图坐标系等
        return true;
    }
    else {
        roiRect = cv::Rect2f(); // 置空
        roiImage = Image();     // 置空
        return false;
    }
}

// 利用roi抠图
// 注意：由于图片像素为整数，返回roiRect为整数对齐后的大小，和图片完全重合，
//       但是和roi的最小外接矩形未必完全重合
bool Widget::getRoiImageRotated(const Image &image,       // 输入：图像
                                const Roi &roi,           // 输入：roi区域列表
                                Image &roiImage,          // 输出：裁剪后的区域
                                cv::RotatedRect &roiRect, // 输出：roi区域的最小外接矩形（不包括原图片外区域）
                                bool tryInPlace,          // 输入：true 输出图像尽量在原图上构建; false 不影响原图
                                bool isMarginTransparent  // 输入：roi区域外的设置为透明区域
) {
    cv::Mat mat = image.image_.get();
    auto cropped = roi.roiImage(mat, cv::Scalar(0, 0, 0, 0), tryInPlace, isMarginTransparent);
    roiImage.image_ = cropped.first;
    roiRect = cropped.second;
    return true;
}


// 增加附着显示层
void Widget::Impl::appendOsd(bool &isFirst, const std::shared_ptr<Osd> &osd) {
    osd->isFirstInArray_ = isFirst;
    isFirst = false;
    this->runTimeOsds_->push_back(osd);
}

// 增加附着显示层（线程安全）
void Widget::Impl::appendOsd(bool &isFirst, const std::string &name, const std::shared_ptr<Osd> &osd) {
    osd->isFirstInArray_ = isFirst;
    isFirst = false;
    this->runTimeOsdsEx_->insert({ name, osd });
}

// 增加附着显示层
void Widget::Impl::appendOsd(bool &isFirst, const std::string &text, const anypro::any &visiableObject) {
    auto varLock = hi_unique_lock(*thiz_);
    const auto &varOp = varGetOp(visiableObject);
    // 处理数组类型
    if (varOp != nullptr && varOp->toVarList) {
        const std::vector<anypro::any> &vector = varOp->toVarList(visiableObject);
        bool isFirst2 = true;
        for(size_t i = 0; i < vector.size(); ++i) {
            const anypro::any &item = vector[i];
            std::string newText = strJoin({ text, fmt::format("{}", i) }, ",", true);
            this->appendOsd(isFirst2, newText, item);
            //std::shared_ptr<Osd> osd = Osd::convertFrom(item);
            //if (osd)
            //    appendOsd(osd);
        }
    }
    // 处理映射类型
    else if (varOp != nullptr && varOp->toVarMap) {
        const std::map<std::string, anypro::any> &map = varOp->toVarMap(visiableObject);
        bool isFirst2 = true;
        for (const auto &item : map) {
            //appendOsd(item.first, item.second);
            std::string newText = strJoin({ text, item.first }, ",", true);
            this->appendOsd(isFirst2, newText, item.second);
            //std::shared_ptr<Osd> osd = Osd::convertFrom(item.second);
            //if (osd)
            //    appendOsd(item.first, osd);
        }
    }
    else {
        std::shared_ptr<Osd> osd = Osd::convertFrom(visiableObject);
        if (osd) {
            osd->labels_ = text;
            this->appendOsd(isFirst, osd);
        }
    }
}

// 增加附着显示层
void Widget::Impl::appendOsd(bool &isFirst, const std::string &name, const std::string &text, const anypro::any &visiableObject) {
    auto varLock = hi_unique_lock(*thiz_);
    const auto &varOp = varGetOp(visiableObject);

    // 处理数组类型
    if (varOp != nullptr && varOp->toVarList) {
        const std::vector<anypro::any> &vector = varOp->toVarList(visiableObject);
        bool isFirst2 = true;
        for (size_t i = 0; i < vector.size(); ++i) {
            const anypro::any &item = vector[i];
            std::string newText = strJoin({ text, fmt::format("{}", i) }, ",", true);
            appendOsd(isFirst2, name, newText, item);
            //std::shared_ptr<Osd> osd = Osd::convertFrom(item);
            //if (osd)
            //    appendOsd(name, osd);
        }
    }
    // 处理映射类型
    else if (varOp != nullptr && varOp->toVarMap) {
        const std::map<std::string, anypro::any> &map = varOp->toVarMap(visiableObject);
        bool isFirst2 = true;
        for (const auto &item : map) {
            //appendOsd(fmt::format("{}.{}", name, item.first), item.second);
            std::string newText = strJoin({ text, item.first }, ",", true);
            appendOsd(isFirst2, name, newText, item.second);
            //std::shared_ptr<Osd> osd = Osd::convertFrom(item.second);
            //if (osd)
            //    appendOsd(name, osd);
        }
    }
    else {
        std::shared_ptr<Osd> osd = Osd::convertFrom(visiableObject);
        if (osd) {
            osd->labels_ = text;
            appendOsd(isFirst, name, osd);
        }
    }
}


// 增加附着显示层
void Widget::appendOsd(const std::shared_ptr<Osd> &osd) {
    bool isFirst = true;
    impl_->appendOsd(isFirst, osd);
}

// 增加附着显示层（线程安全）
void Widget::appendOsd(const std::string &name, const std::shared_ptr<Osd> &osd) {
    bool isFirst = true;
    impl_->appendOsd(isFirst, name, osd);
}

// 增加附着显示层
void Widget::appendOsd(const anypro::any &visiableObject) {
    bool isFirst = true;
    impl_->appendOsd(isFirst, "", visiableObject);
}

// 增加附着显示层
void Widget::appendOsd(const std::string &name, const anypro::any &visiableObject) {
    bool isFirst = true;
    impl_->appendOsd(isFirst, name, "", visiableObject);
}

typename mutex_trait<Widget>::type &mutex_trait<Widget>::get(const Widget &widget) {
    assertVarGlobalNotLocked();
    return hi_get_mutex(static_cast<const BindingData &>(widget));
}

WindowlessWidget::WindowlessWidget()
    : Widget(nullptr, 0, { "", "", Widget::kInternalModule}) {
}

std::shared_ptr<Widget> WindowlessWidget::newInstance() {
    return std::dynamic_pointer_cast<Widget>(std::shared_ptr<WindowlessWidget>(new WindowlessWidget()));
}

// 数据转存json对象
nlohmann::json WindowlessWidget::saveToJson() const {
    const_cast<nlohmann::json &>(jsonConfig_) = Widget::saveToJson();
    return jsonConfig_;
}

// 数据由json重建
void WindowlessWidget::loadFromJson(const nlohmann::json &json) {
    Widget::loadFromJson(json);
    jsonConfig_ = json;
}

// 获取当前的对话框窗口
WidgetDialog *WindowlessWidget::Impl::getWidgetDialog() {
    // 对话框内部组件1：配置框
    const char *CAMERA_DIALOG_NAME = "configureDialog";

    // 直接 findChild<WidgetDialog *> 不返回？why？需要调用 qRegisterMetaType？
    // WidgetDialog *widgetDialog = widgetWindow->findChild<WidgetDialog *>(CAMERA_DIALOG_NAME);

    // widgetWindow不一定就是父窗口
    // WidgetDialog *widgetDialog = dynamic_cast<WidgetDialog *>(widgetWindow->findChild<QDialog *>(CAMERA_DIALOG_NAME));

    QWidget *widgetWindow = thiz_->getWindow();
    if (widgetWindow == nullptr) return nullptr;

    WidgetDialog *widgetDialog = nullptr;
    QVariant vWidgetDialog = widgetWindow->property(CAMERA_DIALOG_NAME);
    if (vWidgetDialog.isValid() && vWidgetDialog.canConvert<std::shared_ptr<QWidget *>>()) {
        auto shared = vWidgetDialog.value<std::shared_ptr<QWidget *>>();
        if (shared) {
            widgetDialog = dynamic_cast<WidgetDialog *>(*shared);
        }
    }

    return widgetDialog;
}
