#include "ui/layer_manager.h"
#include "ui/widget_dialog.h"
#include "utils/log.h"
#include "ui/roi/roi_fullimage.h"

#include <QMainWindow>


class LayerManager::Impl {
public:
    Impl(LayerManager *thiz)
        : thiz_(thiz), updateCount_(0), disableUpdateGui_(false) {
    }

    LayerManager *thiz_;

    void setImageController();

    VMap<std::shared_ptr<UiLayerTool>> layerTools_;     // UiLayerTool列表(key为层名，允许重复)

    std::shared_ptr<UiLayerTool> initializingTask_;     // 正在初始绘制中的UiLayerTool任务
    std::shared_ptr<UiLayerTool> focusedLayerTool_;     // 当前获取焦点（并且处理中的）UiLayerTool

    QWidget            *widget_{nullptr};               // 关联的窗口对象（widget_ 和 painter_ 二选一）
    QPainter           *painter_{nullptr};              // 关联的绘图对象（widget_ 和 painter_ 二选一）
    ImageController    *imageController_{nullptr};      // widget_的父ImageController窗口（仅选widget_时有效）
    QSize               imageSize_;                     // 当选用painter_时，指定原始图像的大小（以便和OSD/ROI坐标对齐）
    QSizeF              painterSize_;                   // 当选用painter_时，绘图区域的大小

    int                 updateCount_{0};
    std::chrono::steady_clock::time_point updateTime_;  // 上一次更新时间
    QExTimerHandler     deferUpdateTimer_;              // 延迟更新

    bool                isEditable_{false};             // 是否可编辑窗口
    std::atomic<bool>   disableUpdateGui_;              // 是否禁止更新关联的窗口对象


    // 即将删除的对象
    std::map<std::shared_ptr<UiLayerTool>, VMap<std::shared_ptr<UiLayerTool>>::iterator> aboutToRemoves_;
    std::atomic<bool>   isRemoving_;
    size_t completeRemove(bool isRemoving);

    // 关闭所有层
    void closeAllLayers();

    // 颜色分配器
    ColorManager        colorManager_;
};

// 定向事件投递：等价原 listeners_ 回调派发，直接转发到目标 UiLayerTool。
// 供 remove()/close() 发送 QEvent::Close 使用；不做焦点门控，保证正在拖拽的 ROI 也能收到。
bool LayerManager::eventFilter(UiLayerTool *layerTool, QEvent *event) {
    if (layerTool == nullptr || event == nullptr) return false;

    return layerTool->handleEvent(event);
}

LayerManager::LayerManager()
    : impl_(new Impl(this)) {
    impl_->focusedLayerTool_ = nullptr;
    impl_->widget_ = nullptr;
    impl_->painter_ = nullptr;
    impl_->imageController_ = nullptr;
    impl_->isEditable_ = true;
    impl_->isRemoving_ = false;

    auto updateWidget = [this]() {
        if (!impl_->disableUpdateGui_ && impl_->widget_) {
            this->update();
        }
    };
    hiddenLayers_.onChanged(updateWidget);

    isOsdLabelVisible_ = true;
}

LayerManager::~LayerManager() {
    close();

    // 先保存到临时变量，再清除 layerTools_
    // 避免内部的layerTool析构时，再次调用到layerTools_结构
    LOG_INFO("this = {} {}", this, impl_->layerTools_.size());
    auto layerTools = impl_->layerTools_;
    impl_->layerTools_.clear();
    layerTools.clear();

    if (impl_->widget_ != nullptr) {
        impl_->widget_->removeEventFilter(this);
    }
}

void LayerManager::initialize(QWidget *widget) {
    if (impl_->widget_ != nullptr) return; //already initialized
    impl_->widget_ = widget;
    impl_->setImageController();

    // ============================ 方案 B 关键修复 ============================
    // 原始实现把 PromiseEventFilter 单例安装到 QApplication 上，属于"应用级事件过滤器"。
    // 重构后改为把 this 安装到 imageViewer 上，属于"控件级事件过滤器"。
    //
    // Qt 在分发鼠标移动事件时（见 QApplication::notify 的 MouseMove 分支）：
    //   若 (控件未开启 mouseTracking && 无按键 && 事件为 MouseMove)
    //       则只调用 sendThroughApplicationEventFilters()，
    //       不调用 notify_helper() —— 而控件级过滤器恰好在 notify_helper 内部被触发。
    //   否则走 notify_helper()，控件级过滤器可正常收到。
    //
    // 因此：控件级过滤器对"未按任何键的 MouseMove"（悬停）默认收不到，
    //       只有当鼠标按下（buttons() != 0）时才会收到。
    //       实测表现即为"悬停时一律 ArrowCursor，只有按下才切换光标"。
    //
    // 修复：给 imageViewer 开启鼠标跟踪，使无按键的 MouseMove 也进入 notify_helper，
    //       控件级过滤器即可收到悬停事件，恢复"悬停即更新光标"的原始行为。
    impl_->widget_->setMouseTracking(true);
    // =======================================================================

    impl_->widget_->installEventFilter(this);
}

void LayerManager::initialize(QPainter *painter, const QSize &imageSize) {
    if (impl_->painter_ != nullptr) return; //already initialized
    impl_->painter_ = painter;
    impl_->imageSize_ = imageSize;

    if (impl_->painter_ != nullptr) {
        impl_->painterSize_ = impl_->painter_->clipBoundingRect().size();
        LOG_DEBUG("imageSize = {}, cropSize = {}", imageSize, impl_->painter_->clipBoundingRect().size());
    }
}

void LayerManager::close() {
    impl_->disableUpdateGui_ = true;
    qClearTimeout(impl_->deferUpdateTimer_);

    this->cancelInitializingTask();

    impl_->closeAllLayers();
}

void LayerManager::Impl::closeAllLayers() {
    auto layerTools = this->layerTools_;
    for (auto layerTool : layerTools) {
        layerTool.second->close();
    }
}

void LayerManager::paint(QPainter &qp, bool isDrawHotSpot) {
    this->paint(impl_->layerTools_, qp, isDrawHotSpot);
}

void LayerManager::paint(const VMap<std::shared_ptr<UiLayerTool>> &layerTools, QPainter &qp, bool isDrawHotSpot) {
    for (const auto &item : layerTools) {
        auto layerTool = item.second;
        if (!isLayerToolDisabled(layerTool.get())) {
            qp.setBrush(Qt::NoBrush);
            qp.setPen(Qt::NoPen);
            layerTool->paint(qp, isDrawHotSpot);
        }
    }
}

void LayerManager::update() {
    if (!this->isUpdateGuiDisabled() && impl_->widget_) {
        static const int MIN_UPDATE_TIME_MS = (1000 / 24);   // 最高更新不超过24帧

#if 1
        impl_->widget_->update();
#elif 0
        if (impl_->deferUpdateTimer_.isValid()) {
            ++impl_->updateCount_;
            LOG_WARN("defer upate = {}", impl_->updateCount_);
        }
        else {
            impl_->updateCount_ = 0;
            impl_->deferUpdateTimer_ = qSetTimeout(LOC, [this](const Loc &) {
                impl_->widget_->update();
                if (impl_->updateCount_ > 0) {
                    this->update();
                }
            }, MIN_UPDATE_TIME_MS);
        }
#else
        auto now = std::chrono::steady_clock::now();
        auto updateInterval = now - impl_->updateTime_;
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(updateInterval).count();

        qClearTimeout(impl_->deferUpdateTimer_);
        if (ms < MIN_UPDATE_TIME_MS) {
            LOG_WARN("defer upate = {}", MIN_UPDATE_TIME_MS - ms);
            impl_->deferUpdateTimer_ = qSetTimeout(LOC, [this, now](const Loc &) {
                impl_->updateTime_ = std::chrono::steady_clock::now();
                impl_->widget_->update();
            }, MIN_UPDATE_TIME_MS - ms);
        }
        else {
            impl_->updateTime_ = now;
            impl_->widget_->update();
        }
#endif
    }
}

bool LayerManager::eventFilter(QObject *obj, QEvent *event) {
    // 单点控件级过滤器：仅处理本控件（imageViewer）的事件
    if (obj != impl_->widget_) {
        return QObject::eventFilter(obj, event);
    }

    switch (event->type()) {
        case QEvent::HoverMove:
        case QEvent::MouseMove:
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
        case QEvent::MouseButtonDblClick: {
            const VMap<std::shared_ptr<UiLayerTool>> &layerTools = impl_->layerTools_;
            for (const auto &[key, layerTool] : layerTools) {   // 先非全图 ROI
                if (!std::dynamic_pointer_cast<UiRoiFullImage>(layerTool)) {
                    this->dispatchEvent(layerTool.get(), event);
                }
            }
            for (const auto &[key, layerTool] : layerTools) {   // 全图 ROI 最后
                if (std::dynamic_pointer_cast<UiRoiFullImage>(layerTool)) {
                    this->dispatchEvent(layerTool.get(), event);
                }
            }
            break;
        }
        default: {
            break;
        }
    }
    return false;                                  // 与原实现一致: 不消费事件
}

bool LayerManager::dispatchEvent(UiLayerTool *layerTool, QEvent *event) {
    // 对应原 LayerManager::eventFilter(UiLayerTool*, QEvent*)
    if (layerTool == nullptr || event == nullptr) return false;

    if (impl_->focusedLayerTool_ && impl_->focusedLayerTool_.get() != layerTool) {
        return false;                              // 焦点门控: 有焦点时只投递给它
    }
    return layerTool->handleEvent(event);          // 转发到具体 ROI
}

void LayerManager::setInitializingTask(UiLayerTool *task) {
    if (task == nullptr) {
        impl_->initializingTask_ = nullptr;
        return;
    }
    impl_->initializingTask_ =  task->shared_from_this();
}

void LayerManager::clearInitialingTask(UiLayerTool *task) {
    if (task == nullptr || impl_->initializingTask_.get() == task) {
        impl_->initializingTask_.reset();
    }
}

bool LayerManager::cancelInitializingTask() {
    std::shared_ptr<UiLayerTool> task = impl_->initializingTask_;
    if (task == nullptr) return false;

    impl_->initializingTask_.reset();   // 先摘牌，之后 task->cancelInitialize() 内部再清除也安全
    task->cancelInitialize();           // 由 UiRoi 覆写并转发到各 ROI 的 cancelInit()

    return true;
}

// 焦点管理: 设定某个layerTool组件选中
void LayerManager::setFocusedLayerTool(UiLayerTool *layerTool) {
    if (layerTool == nullptr)
        impl_->focusedLayerTool_ = nullptr;
    else
        impl_->focusedLayerTool_ = layerTool->shared_from_this();
    //this->update();

    LOG_INFO("===> setFocusedlayerTool: {}", (void *)layerTool);
    if (layerTool != nullptr) {
        emit this->focusIn(layerTool);
    }
}

UiLayerTool *LayerManager::getFocusedLayerTool() const {
    return impl_->focusedLayerTool_.get();
}

bool LayerManager::isFocusedOnLayerTool() const {
    return impl_->focusedLayerTool_ != nullptr;
}

// 通知位置移动
void LayerManager::notifyMove(UiLayerTool *layerTool) {
    emit this->moveLayer(layerTool);
}

void LayerManager::enableUpdateGui() const {
    impl_->disableUpdateGui_ = false;
}

void LayerManager::disableUpdateGui() const {
    impl_->disableUpdateGui_ = true;
}

OnScopeExit LayerManager::scopedDisableUpdateGui() const {
    disableUpdateGui();
    return OnScopeExit([this] {
        enableUpdateGui();
    });
}

// 是否禁止了更新界面
bool LayerManager::isUpdateGuiDisabled() const {
    return impl_->disableUpdateGui_;
}

// 获取颜色管理器
ColorManager &LayerManager::colorManager() {
    return impl_->colorManager_;
}



// color无效时，根据addressTag分配颜色（addressTag为任意地址数据，但需要保障对同一个layerTool的不同颜色变量能否加以区分）
QColor LayerManager::allocateColor(UiLayerTool *layerTool, const QColor &color, int index) {
    return impl_->colorManager_.allocateColor(color, layerTool->layerName_, layerTool->data_->toolClassName(), index);
}

// 设置颜色值缓存器
void LayerManager::setColorCache(const std::shared_ptr<ColorCache> &colorCache) {
    impl_->colorManager_.setColorCache(colorCache);
}

QStatusBar *LayerManager::statusBar(){
    QWidget *widget = this->widget();

    while (widget != nullptr) {
        WidgetDialog *widgetDialog = dynamic_cast<WidgetDialog *>(widget);
        if (widgetDialog != nullptr)
            return widgetDialog->statusBar();
        QMainWindow *mainWindow = dynamic_cast<QMainWindow *>(widget);
        if (mainWindow != nullptr)
            return mainWindow->statusBar();
        widget = widget->parentWidget();
    }
    return nullptr;
}

// 获取对应的image controller
ImageController *LayerManager::imageController() {
    return impl_->imageController_;
}


void LayerManager::Impl::setImageController() {
    QWidget *widget = thiz_->widget();

    while (widget != nullptr) {
        ImageController *imageController = dynamic_cast<ImageController *>(widget);
        if (imageController != nullptr) {
            this->imageController_ = imageController;
            return;
        }
        widget = widget->parentWidget();
    }

    this->imageController_ = nullptr;
}

void LayerManager::runInitialize(UiLayerTool *layerTool) {
    if (layerTool == nullptr) return;

    // 如果有不能取消的任务, 退出
    if (isFocusedOnLayerTool()) {
        return;
    }

    // 如果有初始化任务未完成, 先取消它
    this->cancelInitializingTask();

    // 登记收回到管理器一处
    this->setInitializingTask(layerTool);

    layerTool->runInitialize();
}

void LayerManager::runEdit(UiLayerTool *layerTool) {
    layerTool->runEdit();
}

// 获取所属窗口
QWidget *LayerManager::widget() const {
    return impl_->widget_;
}

QPainter *LayerManager::painter() const {
    return impl_->painter_;
}

// 获取所属窗口当前的图片
std::shared_ptr<Image> LayerManager::getImage() const {
    if (impl_->painter_ != nullptr)
        return nullptr;

    ImageController *imageController = const_cast<LayerManager *>(this)->imageController();
    if (imageController != nullptr)
        return imageController->getImage();
    return nullptr;
}

// 图像分辨率
QSizeF LayerManager::imageSize() const {
    if (impl_->painter_ != nullptr) {
        return impl_->imageSize_;
        //return impl_->painter_->clipBoundingRect().size();
    }

    ImageController *imageController = const_cast<LayerManager *>(this)->imageController();
    if (imageController != nullptr)
        return imageController->imageSize_;

    return QSizeF(0, 0);
}

// 图像放大倍数
double LayerManager::imageZoom() const {
    if (impl_->painter_ != nullptr)
        return 1;

    ImageController *imageController = const_cast<LayerManager *>(this)->imageController();
    if (imageController != nullptr)
        return imageController->zoom_;

    return 1;
}

// 图像放大区域中心在整体图像的位置（比例 0 - 1）
QPointF LayerManager::imageZoomCenter() const {
    if (impl_->painter_ != nullptr)
        return QPointF(0.5, 0.5);

    ImageController *imageController = const_cast<LayerManager *>(this)->imageController();
    if (imageController != nullptr)
        return cv2qt(imageController->zoomCenter_);

    return QPointF(0.5, 0.5);
}

// 绘图区域的大小
QSizeF LayerManager::widgetSize() const {
    if (impl_->painter_ != nullptr)
        return impl_->painterSize_;

    ImageController *imageController = const_cast<LayerManager *>(this)->imageController();
    if (imageController != nullptr)
        return imageController->imageViewerRect().size();
    else
        return QSizeF(0, 0);
}

// 窗口坐标转成图像坐标
QPointF LayerManager::widgetToImage(const QPointF &pos) const {
    QRectF fullViewRect;     // 图像全图区域: 相对于窗口显示的位置和大小
    QSizeF imageOriginalSize = imageSize();
    getZoomRect(imageOriginalSize,
        widgetSize(),
        imageZoomCenter(),
        imageZoom(),
        nullptr,
        nullptr,
        &fullViewRect);

    const QPointF &imagePos = ::widgetToImage(fullViewRect, imageOriginalSize, pos);
    return imagePos;
}

// 图像坐标转成窗口坐标
QPointF LayerManager::imageToWidget(const QPointF &pos) const {
    QRectF fullViewRect;     // 图像全图区域: 相对于窗口显示的位置和大小
    QSizeF imageOriginalSize = imageSize();
    getZoomRect(imageOriginalSize,
        widgetSize(),
        imageZoomCenter(),
        imageZoom(),
        nullptr,
        nullptr,
        &fullViewRect);

    const QPointF &imagePos = ::imageToWidget(fullViewRect, imageOriginalSize, pos);
    return imagePos;
}

// 窗口坐标转成图像坐标
QLineF LayerManager::widgetToImage(const QLineF &pos) const {
    QPointF p1 = widgetToImage(pos.p1());
    QPointF p2 = widgetToImage(pos.p2());
    return QLineF(p1, p2);
}

// 图像坐标转成窗口坐标
QLineF LayerManager::imageToWidget(const QLineF &pos) const {
    QPointF p1 = imageToWidget(pos.p1());
    QPointF p2 = imageToWidget(pos.p2());
    return QLineF(p1, p2);
}

// 窗口坐标转成图像坐标
QSizeF LayerManager::widgetToImage(const QSizeF &size) const {
    return QSizeF(widgetToImage(size.width()), widgetToImage(size.height()));
}

// 图像坐标转成窗口坐标
QSizeF LayerManager::imageToWidget(const QSizeF &size) const {
    return QSizeF(imageToWidget(size.width()), imageToWidget(size.height()));
}

// 窗口坐标转成图像坐标
QRectF LayerManager::widgetToImage(const QRectF &rect) const {
    return QRectF(widgetToImage(rect.topLeft()), widgetToImage(rect.size()));
}
// 图像坐标转成窗口坐标
QRectF LayerManager::imageToWidget(const QRectF &rect) const {
    return QRectF(imageToWidget(rect.topLeft()), imageToWidget(rect.size()));
}

// 窗口距离转成图像距离
double LayerManager::widgetToImage(double size) const {
    QRectF fullViewRect;     // 图像全图区域: 相对于窗口显示的位置和大小
    QSizeF imageOriginalSize = imageSize();
    getZoomRect(imageOriginalSize,
        widgetSize(),
        imageZoomCenter(),
        imageZoom(),
        nullptr,
        nullptr,
        &fullViewRect);

    return size * imageOriginalSize.width() / fullViewRect.width();
}

// 图像距离转成窗口距离
double LayerManager::imageToWidget(double size) const {
    QRectF fullViewRect;     // 图像全图区域: 相对于窗口显示的位置和大小
    QSizeF imageOriginalSize = imageSize();
    getZoomRect(imageOriginalSize,
        widgetSize(),
        imageZoomCenter(),
        imageZoom(),
        nullptr,
        nullptr,
        &fullViewRect);

    return size * fullViewRect.width() / imageOriginalSize.width();
}


// 是否可编辑窗口
bool LayerManager::isEditable() const {
    return impl_->isEditable_;
}

// 是否可编辑窗口
void LayerManager::setEditable(bool isEditable) {
    impl_->isEditable_ = isEditable;
}

bool LayerManager::isValid(const UiLayerTool *layerTool) const {
    if (layerTool == nullptr) return false;

    //assert(this == layerTool->layerManager_);
    auto &layerTools = impl_->layerTools_;
    auto it = layerTools.begin();
    while (it != layerTools.end()) {
        if (it->second.get() == layerTool) {
            return true;
        }
    }

    return false;
}

size_t LayerManager::Impl::completeRemove(bool isRemoving) {
    size_t removeCount = 0;
    if (!isRemoving) {
        removeCount = this->aboutToRemoves_.size();
        for (auto &aboutToRemove : this->aboutToRemoves_) {
            auto it = aboutToRemove.second;

            if (this->initializingTask_ && this->initializingTask_.get() == it->second.get()) {
                this->initializingTask_.reset();
            }

            this->layerTools_.erase(it);
        }
        this->aboutToRemoves_.clear();

        LOG_DEBUG("layerTools.size() = {}", this->layerTools_.size());
        if (!this->disableUpdateGui_ && this->widget_) {
            thiz_->update();
        }
    }

    this->isRemoving_.exchange(isRemoving);

    return removeCount;
}

size_t LayerManager::remove(const UiLayerTool *layerTool) {
    //std::shared_ptr<UiLayerTool> thiz = std::dynamic_pointer_cast<UiLayerTool>(layerTool->shared_from_this());
    //assert(this == layerTool->layerManager_);
    auto &layerTools = impl_->layerTools_;
    LOG_DEBUG("layerTools.size() = {}, remove = {}", layerTools.size(), layerTool);


    //vector 删除办法，不适用VList
    // layerTools.erase(std::remove(layerTools.begin(), layerTools.end(), nullptr), layerTools.end());

    bool isRemoving = impl_->isRemoving_.exchange(true);

    // 此时layerTool可能已经删除，只能根据指针匹配，不可以根据层名快速查找！
    auto it = layerTools.begin();
    while (it != layerTools.end()) {
        if (it->second.get() == layerTool) {

            // 加入aboutToRemoves_
            // 1. 防止析构函数中又赋值 shared_ptr，全乱了！！
            // 2. 防止closeEvent冲入
            if (impl_->aboutToRemoves_.find(it->second) == impl_->aboutToRemoves_.end()) {
                impl_->aboutToRemoves_.insert({ it->second, it });
                //LOG_DEBUG("remove {}", it->get());
                QEvent closeEvent(QEvent::Close);
                this->eventFilter(it->second.get(), &closeEvent);
            }
            //std::shared_ptr<UiLayerTool> keeper = *it;
        }
        ++it;
    }

    // 从管理器删除
    return impl_->completeRemove(isRemoving);
}

// 移除层对象
size_t LayerManager::remove(const std::string &layerName, const std::set<std::shared_ptr<LayerTool>> &layerToolSet) {
    auto &layerTools = impl_->layerTools_;
    LOG_DEBUG("layerTools.size() = {}", layerTools.size());


    //vector 删除办法，不适用VList
    // layerTools.erase(std::remove(layerTools.begin(), layerTools.end(), nullptr), layerTools.end());

    bool isRemoving = impl_->isRemoving_.exchange(true);

    auto it = layerTools.find(layerName);
    while (it != layerTools.end() && it->first == layerName) {
        const UiLayerTool *layerTool = it->second.get();
        if (layerTool != nullptr
            && it->second
            && layerToolSet.find(it->second->data_) != layerToolSet.end()
            ) {
            //LOG_DEBUG("remove {}", it->get());
            // 加入aboutToRemoves_
            // 1. 防止析构函数中又赋值 shared_ptr，全乱了！！
            // 2. 防止closeEvent冲入
            if (impl_->aboutToRemoves_.find(it->second) == impl_->aboutToRemoves_.end()) {
                impl_->aboutToRemoves_.insert({ it->second, it });
                QEvent closeEvent(QEvent::Close);
                this->eventFilter(it->second.get(), &closeEvent);
            }
        }
        ++it;
    }

    // 从管理器删除
    return impl_->completeRemove(isRemoving);
}

size_t LayerManager::remove(const std::string &layerName) {
    auto &layerTools = impl_->layerTools_;
    LOG_DEBUG("layerTools.size() = {}", layerTools.size());


    //vector 删除办法，不适用VList
    // layerTools.erase(std::remove(layerTools.begin(), layerTools.end(), nullptr), layerTools.end());

    bool isRemoving = impl_->isRemoving_.exchange(true);

    auto it = layerTools.find(layerName);
    while (it != layerTools.end() && it->first == layerName) {
        const UiLayerTool *layerTool = it->second.get();
        if(layerTool != nullptr) {
            //LOG_DEBUG("remove {}", it->get());
            // 加入aboutToRemoves_
            // 1. 防止析构函数中又赋值 shared_ptr，全乱了！！
            // 2. 防止closeEvent冲入
            if (impl_->aboutToRemoves_.find(it->second) == impl_->aboutToRemoves_.end()) {
                impl_->aboutToRemoves_.insert({ it->second, it });
                QEvent closeEvent(QEvent::Close);
                this->eventFilter(it->second.get(), &closeEvent);
            }
        }
        ++it;
    }

    // 从管理器删除
    return impl_->completeRemove(isRemoving);
}


// 移除所有同前缀的层
size_t LayerManager::removeByLayerPrefix(const std::string &layerNamePrefix) {
    auto &layerTools = impl_->layerTools_;
    LOG_DEBUG("layerTools.size() = {}", layerTools.size());


    //vector 删除办法，不适用VList
    // layerTools.erase(std::remove(layerTools.begin(), layerTools.end(), nullptr), layerTools.end());

    bool isRemoving = impl_->isRemoving_.exchange(true);

    auto it = layerTools.lower_bound(layerNamePrefix);

    while (it != layerTools.end() &&
        strStartWith(it->first, layerNamePrefix)) {
        const UiLayerTool *layerTool = it->second.get();
        if (layerTool != nullptr) {
            //LOG_DEBUG("remove {}", it->get());
            // 加入aboutToRemoves_
            // 1. 防止析构函数中又赋值 shared_ptr，全乱了！！
            // 2. 防止closeEvent冲入
            if (impl_->aboutToRemoves_.find(it->second) == impl_->aboutToRemoves_.end()) {
                impl_->aboutToRemoves_.insert({ it->second, it });
                QEvent closeEvent(QEvent::Close);
                this->eventFilter(it->second.get(), &closeEvent);
            }
        }
        ++it;
    }

    // 从管理器删除
    return impl_->completeRemove(isRemoving);

}

size_t LayerManager::removeAllLayerTools() {
    impl_->closeAllLayers();
    // 先保存到临时变量，再清除 layerTools_
    // 避免内部的layerTool析构时，再次调用到layerTools_结构

    bool isRemoving = impl_->isRemoving_.exchange(true);
    auto &layerTools = impl_->layerTools_;
    for (auto it = layerTools.begin(); it != layerTools.end(); ++it) {
        //LOG_DEBUG("remove {}", it->get());
        // 加入aboutToRemoves_
        // 1. 防止析构函数中又赋值 shared_ptr，全乱了！！
        // 2. 防止closeEvent冲入
        if (impl_->aboutToRemoves_.find(it->second) == impl_->aboutToRemoves_.end()) {
            impl_->aboutToRemoves_.insert({ it->second, it });
            QEvent closeEvent(QEvent::Close);
            this->eventFilter(it->second.get(), &closeEvent);
        }
    }
    impl_->layerTools_.clear();

    // 从管理器删除
    return impl_->completeRemove(isRemoving);
}

VMap<std::shared_ptr<UiLayerTool>> &LayerManager::layerTools() {
    return impl_->layerTools_;
}

bool LayerManager::isLayerDisabled(const std::string &layerName) const {
    if (hiddenLayers_.has(layerName))
        return true;
    else
        return false;
}

bool LayerManager::isLayerToolDisabled(const UiLayerTool *layerTool) const {
    return isLayerDisabled(layerTool->layerName_);
}

void LayerManager::setHiddenLayer(const VStrSet& hiddenlayers) {
    hiddenLayers_ = hiddenlayers;
}