#include "ui/roi/roi_fullimage.h"
#include "ui/layer_manager.h"
#include "utils/log.h"
#include "utils/qt_utils.h"
#include "utils/event_holder.h"

#include <QPainter>
#include <QKeyEvent>
#include <QStyleOption>


static void roiInitTable(RoiFullImage *roi) {
    roi->cfgTable_->push_back({ "zoom", &roi->zoom_ });
    roi->cfgTable_->push_back({ "zoomCenter", &roi->zoomCenter_ });
}

RoiFullImage::RoiFullImage()
    : Roi("full_image", Roi::kInternal) {
    roiInitTable(this);
    this->zoom_ = 1;
    this->zoomCenter_ = cv::Point2f{ 0.5f, 0.5f };
}

RoiFullImage::RoiFullImage(const RoiFullImage &right)
    : Roi(right) {
    roiInitTable(this);
    this->zoom_ = right.zoom_;
    this->zoomCenter_ = right.zoomCenter_;
}

cv::RotatedRect RoiFullImage::minAreaRect() const {
    return cv::RotatedRect();
}

// 获取roi区域的图像(超出图像范围的部分, 使用patchBgra填充)
std::pair<cv::Mat, cv::RotatedRect> RoiFullImage::roiImage(const cv::Mat &inputImage, const cv::Scalar &patchBgra, bool tryInPlace, bool isMarginTransparent) const {
    return Roi::roiImage(inputImage, patchBgra, tryInPlace, isMarginTransparent);
}

// 获取姿态
Attitude RoiFullImage::getAttitude() const {
    Attitude ret;
    ret.score_ = 0;
    ret.radian_ = 0;
    return ret;
}

bool RoiFullImage::contains(const cv::Point2f &) const {
    return true;
}

class UiRoiFullImage::Impl {
public:
    Impl(UiRoiFullImage *thiz) : thiz_(thiz) {}

    UiRoiFullImage                 *thiz_;
    std::shared_ptr<RoiFullImage>   data_;                      // 数据对象
    std::shared_ptr<QPointF>        selectStart_;               // 选择开始位置(相对于父窗口的位置)
    QPointF                         selectEnd_;                 // 选择结束位置(相对于父窗口的位置)
    EventHolder                     eventHolder_;               // 数据绑定句柄
    EventHolder                     eventHolder2_;              // 事件句柄

    // 平移状态缓存(拖拽开始时记录, 避免每帧重复计算)
    QSizeF                          imageOriginalSize_;         // 进入平移时的图像尺寸快照
    QSizeF                          imageWindowSize_;           // 进入平移时的窗口尺寸快照
    QPointF                         imageDragStartPos_;         // runMoving 起点(窗口坐标)
    QPointF                         imageZoomCenter_;           // 进入平移时的 zoomCenter 快照
    double                          imageZoomRatio_{1.0};       // 进入平移时的 zoom 快照

    void showPosition(const cv::Point2f *pos);

    void runMenuLayerTool(const std::shared_ptr<UiLayerTool> &uiLayerTool, const QPoint &pos);  // 层工具的菜单
    void runMenu(const QPoint &pos);    // 默认的菜单
};

UiRoiFullImage::UiRoiFullImage(const std::shared_ptr<Roi> &roi)
    : UiRoi(roi), impl_(new Impl(this)) {
    impl_->selectStart_ = nullptr;      // 初始移动起点
    impl_->selectEnd_ = QPointF(0, 0);

    impl_->data_ = std::dynamic_pointer_cast<RoiFullImage>(data_);

    impl_->eventHolder_ += impl_->data_->zoom_.onChanged([=] {
        const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
        if (layerManager) {
            ImageController *imageController = layerManager->imageController();
            if (imageController) {
                emit imageController->imageHover(QPointF(0, 0), false);
            }
        }
    });
}

UiRoiFullImage::~UiRoiFullImage() {
    impl_->eventHolder_.clear();
}

void UiRoiFullImage::paint(QPainter &qp, bool isDrawHotSpot) {
    if (impl_->data_ && impl_->data_->isInitialized_)
        impl_->data_->paint(*this, qp, true, (isDrawHotSpot && !impl_->selectStart_));
}

void RoiFullImage::paint(UiRoi &uiRoi_, QPainter &qp, bool isFirstInGroup, bool isDrawHotSpot) {
    (void)isFirstInGroup;
    (void)isDrawHotSpot;

    UiRoiFullImage &uiRoi = static_cast<UiRoiFullImage &>(uiRoi_);
    // 仅处于移动动态中才画
    if (!uiRoi.impl_->selectStart_) return;

    double x = std::min(uiRoi.impl_->selectStart_->x(), uiRoi.impl_->selectEnd_.x());
    double y = std::min(uiRoi.impl_->selectStart_->y(), uiRoi.impl_->selectEnd_.y());
    double rx = std::max(uiRoi.impl_->selectStart_->x(), uiRoi.impl_->selectEnd_.x());
    double ry = std::max(uiRoi.impl_->selectStart_->y(), uiRoi.impl_->selectEnd_.y());

    qp.setRenderHints(QPainter::Antialiasing);
#if 1
    qp.save();

    // 画矩形
    qreal lineWidth = ROI_LINE_WIDTH;
#define ROI_FOCUS_COLOR   QColor(255, 60, 25, 230)
#define ROI_UNFOCUS_COLOR QColor(200, 80, 25, 230)
    QColor color = uiRoi.widget()->hasFocus() ? ROI_FOCUS_COLOR : ROI_UNFOCUS_COLOR;
    //QBrush brush(color);
    //brush.setStyle(Qt::BrushStyle::SolidPattern);
    QPen pen(color, lineWidth);
    pen.setStyle(Qt::PenStyle::DotLine);
    pen.setCapStyle(Qt::PenCapStyle::RoundCap);
    pen.setJoinStyle(Qt::PenJoinStyle::RoundJoin);
    qp.setPen(pen);
    QRectF rect = { x, y, rx - x, ry - y  };
    qp.drawRect(rect);

    qp.restore();
#endif
}

bool RoiFullImage::equals(const Roi &other) const {
    RoiFullImage *otherFullImage = dynamic_cast<RoiFullImage*>(const_cast<Roi*>(&other));
    if (otherFullImage == nullptr) {
        return false;
    }

    return this->zoom_ == otherFullImage->zoom_ && this->zoomCenter_ == otherFullImage->zoomCenter_;
}

// 计算在旧的图像中的位置
QPointF UiRoiFullImage::oldWidgetToImage(const QPointF &pos) const {
    QRectF fullViewRect;     // 图像全图区域: 相对于窗口显示的位置和大小
    getZoomRect(impl_->imageOriginalSize_,
                impl_->imageWindowSize_,
                impl_->imageZoomCenter_,
                impl_->imageZoomRatio_,
                nullptr,
                nullptr,
                &fullViewRect);

    return ::widgetToImage(fullViewRect, impl_->imageOriginalSize_, pos);
}

// ==================================================
// 平移拖拽处理(原runMoving重构)
// ==================================================
void UiRoiFullImage::runMoving(const QPointF &startPos) {
    // 未命中其他ROI: 进入平移拖拽, 记录初始状态(和原runMoving启动逻辑一致)
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return;

    impl_->imageOriginalSize_ = imageSize();
    impl_->imageWindowSize_   = this->widget()->size();
    impl_->imageZoomCenter_   = imageZoomCenter();
    impl_->imageZoomRatio_    = imageZoom();

    impl_->imageDragStartPos_ = oldWidgetToImage(startPos);

    // 移动状态(原 finally 中 setFocusedLayerTool(nullptr) 的配对项)
    layerManager->setFocusedLayerTool(this);
    this->widget()->grabMouse(Qt::SizeAllCursor);
    m_state = FullImageState::DraggingMove;
}

// ============================================================
// handleDraggingEvents: 视图平移中(原 runMoving 的 doWhile 循环体)
// ============================================================
bool UiRoiFullImage::handleDraggingEvent(QEvent *event) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return false;

    // 鼠标移动: 更新zoomCenter(和原waitMouseMove回调逻辑100%一致)
    if (event->type() == QEvent::MouseMove) {
        // 鼠标移动, 移动本组件
        const auto waitMouseMove = [this](QEvent *event) {
            const auto *mouseEvent = dynamic_cast<QMouseEvent *>(event);
            if (!mouseEvent) return false;

            const QPointF &pos = mouseEvent->pos();
            const QPointF &imagePos = oldWidgetToImage(pos);

            LOG_DEBUG("Move from {} => {}", impl_->imageDragStartPos_, pos);
            LOG_DEBUG("Move from {} => {}", impl_->imageDragStartPos_, imagePos);
            LOG_DEBUG("Move from {} => {}", imageZoom(), imageZoomCenter());

            const QPointF &zoomStartPos = imageToZoom(impl_->imageDragStartPos_, impl_->imageOriginalSize_);
            const QPointF &zoomEndPos = imageToZoom(imagePos, impl_->imageOriginalSize_);

            // 新的中心位置
            const QPointF zoomCenter(
                impl_->imageZoomCenter_.x() - (zoomEndPos.x() - zoomStartPos.x()),
                impl_->imageZoomCenter_.y() - (zoomEndPos.y() - zoomStartPos.y())
            );
            // 调整中心点以避免缩放或移动出界
            if (impl_->imageOriginalSize_ != QSizeF(0, 0)) {
                impl_->data_->zoomCenter_ = qt2cv(zoomCenter);
            }

            this->update();
            return true;
        };
        return waitMouseMove(event);
    }

    // 鼠标松开: 退出拖拽, 回到空闲平移状态(对应原finally块)
    if (event->type() == QEvent::MouseButtonRelease) {
        this->widget()->releaseMouse();
        layerManager->setFocusedLayerTool(nullptr);
        this->widget()->setCursor(Qt::ArrowCursor);
        m_state = FullImageState::Idle;
        return true;
    }

    return false;
}

static void getCursorShape(
    const VMap<std::shared_ptr<UiLayerTool>> &layerTools,
    const QPointF &pos,
    Qt::CursorShape &cursorShape,
    std::shared_ptr<UiLayerTool> &uiLayerTool) {

    cursorShape = Qt::ArrowCursor;
    uiLayerTool = nullptr;

    // 判断是否在roi边界和关键点之上
    for (const auto &item : layerTools) {
        auto layerTool = item.second;
        if (std::dynamic_pointer_cast<UiRoiFullImage>(layerTool)) {
            continue;
        }

        if (const std::shared_ptr<UiRoi> &uiRoi = std::dynamic_pointer_cast<UiRoi>(layerTool); uiRoi) {
            Qt::CursorShape mouseDirection;
            if (uiRoi->isOnObject(pos, mouseDirection)) {
                if (!uiRoi->data_->isRef_
                    && !uiRoi->isReadonly_) {
                    cursorShape = mouseDirection;
                }
                else if (mouseDirection != Qt::IBeamCursor) {
                    // Qt::IBeamCursor: 去除文本区域
                    cursorShape = Qt::PointingHandCursor; // Qt::PointingHandCursor作为特殊的"复制品"指示, 不要给正常ROI用
                }

                if (cursorShape != Qt::ArrowCursor) {
                    uiLayerTool = uiRoi;
                    return;
                }
            }
        }

        if (const std::shared_ptr<UiOsd> &uiOsd = std::dynamic_pointer_cast<UiOsd>(layerTool); uiOsd) {
            Qt::CursorShape mouseDirection;
            if (uiOsd->isOnObject(pos, mouseDirection)) {
                cursorShape = mouseDirection;
                uiLayerTool = uiOsd;
                return;
            }
        }
    }

    // 判断其余的姿态
    for (const auto &item : layerTools) {
        auto layerTool = item.second;
        if (std::dynamic_pointer_cast<UiRoiFullImage>(layerTool)) {
            continue;
        }

        const std::shared_ptr<UiRoi> &uiRoi = std::dynamic_pointer_cast<UiRoi>(layerTool);
        if (!uiRoi) continue;
        auto widget = uiRoi->getData()->widget_.lock();
        if (!widget) continue;
        const Widget::RefAttitudes &attitudes = widget->getAttitudes();
        if (attitudes.hasRefVar_) {
            for (size_t i = 1; i < attitudes.attitudes_.size(); ++i) {
                const std::shared_ptr<Attitude> &attitude0 = attitudes.attitudes_.front();
                const std::shared_ptr<Attitude> &attitude1 = attitudes.attitudes_[i];

                const cv::Point2f &pos0 = cvAddAttitude(cvRemoveAttitude(qt2cv(pos), *attitude1), *attitude0);
                Qt::CursorShape mouseDirection;
                if (uiRoi->isOnObject(cv2qt(pos0), mouseDirection)) {
                    cursorShape = Qt::PointingHandCursor; // Qt::PointingHandCursor作为特殊的"复制品"指示, 不要给正常ROI用
                    uiLayerTool = uiRoi;
                    return;
                }
            }
        }
    }
}

// ==================================================
// 接口1: 默认平移/浏览模式
// ==================================================
void UiRoiFullImage::runMove() {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return;

    // 状态初始化
    this->widget()->setCursor(Qt::ArrowCursor);
    impl_->data_->isInitialized_ = true;
    impl_->selectStart_ = nullptr;

    // 进入主循环: 后续事件由 handleEvent 的 Idle 分支处理
    // (原 finally 中的 pendingTask_.clear() 由状态复位承接)
    m_state = FullImageState::Idle;
}

bool UiRoiFullImage::handleMoveEvent(QEvent *event) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return false;
    ImageController *imageController = layerManager->imageController();

    // 鼠标悬停/移动: 实时更新光标和坐标信息(对应原listenEvents中的HoverMove/MouseMove回调)
    if (event->type() == QEvent::HoverMove || event->type() == QEvent::MouseMove) {
        const auto *mouseEvent = dynamic_cast<QMouseEvent *>(event);
        if (!mouseEvent) return false;

        // 设定移动中的顶点
        const QPointF &pos = widgetToImage(mouseEvent->pos());
        if (qIsFinite(pos)) {
            emit imageController->imageHover(pos, true);
        }

        // 调用原getCursorShape逻辑判断光标(命中其他ROI时显示对应光标)
        Qt::CursorShape cursorShape = Qt::ArrowCursor;
        std::shared_ptr<UiLayerTool> uiLayerTool;
        getCursorShape(layerManager->layerTools(), pos, cursorShape, uiLayerTool);
        this->widget()->setCursor(cursorShape);
        return true;
    }

    // 鼠标按下: 判断进入平移/菜单逻辑(对应原MouseButtonPress回调)
    if (event->type() == QEvent::MouseButtonPress) {
        const auto *mouseEvent = dynamic_cast<QMouseEvent *>(event);
        if (!mouseEvent) return false;

        const QPointF &pos = widgetToImage(mouseEvent->pos());
        if (qIsFinite(pos)) {
            emit imageController->imageHover(pos, true);
        }

        // 左键按下: 进入拖拽平移(原: runMoving(pos).then(defer))
        if (mouseEvent->buttons().testFlag(Qt::LeftButton)) {
            runMoving(mouseEvent->pos());

            Qt::CursorShape cursorShape = Qt::ArrowCursor;
            std::shared_ptr<UiLayerTool> uiLayerTool;
            getCursorShape(layerManager->layerTools(), pos, cursorShape, uiLayerTool);
            if (uiLayerTool && uiLayerTool.get() != this) {
                // 借用下通知移动, 只是让其显示ROI信息区域
                layerManager->notifyMove(uiLayerTool.get());
            }
            return true;
        }

        // 右键按下: 弹出菜单(原: runMenuLayerTool/runMenu 的 .then(defer))
        if (mouseEvent->buttons().testFlag(Qt::RightButton)) {
            PTD;
            Qt::CursorShape cursorShape = Qt::ArrowCursor;
            std::shared_ptr<UiLayerTool> uiLayerTool;
            getCursorShape(layerManager->layerTools(), pos, cursorShape, uiLayerTool);
            if (uiLayerTool != nullptr && cursorShape == Qt::PointingHandCursor) {
                impl_->runMenuLayerTool(uiLayerTool, mouseEvent->pos());
            }
            if (uiLayerTool == nullptr) {
                impl_->runMenu(mouseEvent->pos());
            }
            return true;
        }
        return false;
    }

    return false;
}

// ============================================================
// runSelectingImageArea: 进入"框选缩放: 拖拽中"
// 对应原实现 then 分支: setFocusedLayerTool(this) + doWhile 首句 grabMouse
// ============================================================
void UiRoiFullImage::runSelectingImageArea(const QPointF &startPos) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return;

    // 开始框选
    impl_->selectStart_ = std::make_shared<QPointF>(startPos);
    impl_->selectEnd_ = (*impl_->selectStart_);
    m_state = FullImageState::DraggingBox;

    layerManager->setFocusedLayerTool(this);
    this->widget()->setCursor(Qt::SizeBDiagCursor);
    this->update();
}

// ============================================================
// handleSelectingImageArea: 框选拖拽中(原 runSelectingImageArea 的 doWhile 循环体)
// ============================================================
bool UiRoiFullImage::handleSelectingImageArea(QEvent *event) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return false;

    // 鼠标移动, 移动本组件
    const auto waitMouseMove = [this](QEvent *event) {
        const auto *mouseEvent = dynamic_cast<QMouseEvent *>(event);
        if (!mouseEvent) return false;

        const QPointF &pos = mouseEvent->pos();
        this->impl_->selectEnd_ = pos;
        this->update();
        return true;
    };
    if (event->type() == QEvent::MouseMove) {
        return waitMouseMove(event);
    }

    // 鼠标松开
    const auto waitMouseButtonRelease = [this](QEvent *event) {
        // 原 doWhile: 鼠标松开 -> doBreak
        if (this->widget()) this->widget()->releaseMouse();
        // 原 finally: setFocusedLayerTool(nullptr)
        layerManager->setFocusedLayerTool(nullptr);
        // 原 then: 计算 zoom / zoomCenter, 然后回到主循环 runMove()
        applySelectZoomArea();
        runMove();
        return true;
    };
    if (event->type() == QEvent::MouseButtonRelease) {
        return waitMouseButtonRelease(event);
    }

    return false;
}

// ============================================================
// 接口2: 框选放大模式(原runSelectImageArea重构), 进入"框选缩放: 等待起点"
// 对应原实现: setCursor(Cross) + selectStart_=nullptr + pendingTask_.reject()
//            + setFocusedLayerTool(this) + doWhile 等待左键按下
// ============================================================
void UiRoiFullImage::runSelectImageArea() {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return;

    this->widget()->setCursor(Qt::CrossCursor);
    impl_->selectStart_ = nullptr;

    // 等价于原实现中的 pendingTask_.reject():
    // 中断正在进行的平移/框选拖拽(并释放鼠标), 再进入新的等待
    if (m_state == FullImageState::DraggingMove || m_state == FullImageState::DraggingBox) {
        this->widget()->releaseMouse();
    }

    // 等待左键点击(独占焦点)
    layerManager->setFocusedLayerTool(this);
    m_state = FullImageState::WaitForBoxStart;
}

// ============================================================
// handleSelectImageArea: 框选等待起点(原 runSelectImageArea 的 doWhile 循环体)
// ============================================================
bool UiRoiFullImage::handleSelectImageArea(QEvent *event) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return false;

    // 鼠标移动: 保持十字光标
    if (event->type() == QEvent::HoverMove || event->type() == QEvent::MouseMove) {
        this->widget()->setCursor(Qt::CrossCursor);
        return true;
    }

    // 左键按下: 记录框选起点, 进入拖拽框选状态(对应原waitMouseButtonPress回调)
    const auto waitMouseButtonPress = [this](QEvent *event) {
        const auto *mouseEvent = dynamic_cast<QMouseEvent *>(event);
        if (!mouseEvent) return false;

        if (mouseEvent->buttons().testFlag(Qt::LeftButton)) {
            // 开始框选
            runSelectingImageArea(mouseEvent->pos());
            return true;
        }
        return false;
    };
    if (event->type() == QEvent::MouseButtonPress) {
        return waitMouseButtonPress(event);
    }

    return false;
}

// ============================================================
// applySelectZoomArea: 把框选矩形换算为 zoom_ / zoomCenter_
// 对应原 runSelectImageArea 尾部 then 分支中的计算
// ============================================================
void UiRoiFullImage::applySelectZoomArea() {
    if (!impl_->selectStart_) return;

    // 设定父窗口的 zoom_ 和 zoomCenter_ 属性
    double x = std::min(impl_->selectStart_->x(), impl_->selectEnd_.x());
    double y = std::min(impl_->selectStart_->y(), impl_->selectEnd_.y());
    double rx = std::max(impl_->selectStart_->x(), impl_->selectEnd_.x());
    double ry = std::max(impl_->selectStart_->y(), impl_->selectEnd_.y());
    impl_->selectStart_ = nullptr;

    QPointF pos{ x, y };
    QSizeF size{ rx - x, ry - y };
    QRectF rect{ pos, size };
    QRectF imageRect = widgetToImage(rect);
    if (imageRect.width() < ZOOM_MIN_PIXEL)
        imageRect.setWidth(ZOOM_MIN_PIXEL);
    if (imageRect.height() < ZOOM_MIN_PIXEL)
        imageRect.setHeight(ZOOM_MIN_PIXEL);

    //x = imageRect.x();
    //rx = imageRect.right();
    //y = imageRect.y();
    //ry = imageRect.bottom();

    QSizeF imageOriginalSize = imageSize();
    //if (x < 0) x = 0;
    //if (rx > imageOriginalSize.width()) rx = imageOriginalSize.width();
    //if (y < 0) y = 0;
    //if (ry > imageOriginalSize.height()) ry = imageOriginalSize.height();

    double zoom = std::min(imageOriginalSize.width() / imageRect.width(),
                           imageOriginalSize.height() / imageRect.height());
    QPointF zoomCenter = { imageRect.center().x() / imageOriginalSize.width(),
                           imageRect.center().y() / imageOriginalSize.height() };

    constexpr int MIN_ZOOM_SIZE = 10;
    if (zoom * imageOriginalSize.width() > MIN_ZOOM_SIZE
        && zoom * imageOriginalSize.height() > MIN_ZOOM_SIZE
        && zoomCenter.x() >= 0 && zoomCenter.x() < 1
        && zoomCenter.y() >= 0 && zoomCenter.y() < 1) {
        impl_->data_->zoom_ = zoom;
        impl_->data_->zoomCenter_ = qt2cv(zoomCenter);

        this->update();
    }

    LOG_INFO("imageRect = {}, imageSize = {}", imageRect, imageOriginalSize);
}

// ==================================================
// ROI上右键菜单
// ==================================================
void UiRoiFullImage::Impl::runMenuLayerTool(const std::shared_ptr<UiLayerTool> &uiLayerTool, const QPoint &pos) {
    const std::shared_ptr<LayerManager> layerManager = thiz_->layerManager_.lock();
    if (!layerManager || !thiz_->widget()) return;
    const ImageController *imageController = layerManager->imageController();
    if (!imageController) return;

    // 1. 构造菜单(和原代码完全一致)
    QMenu menu(thiz_->widget());
    menu.setLayoutDirection(Qt::LeftToRight);

    auto colorNames = uiLayerTool->getColorNames();
    if (colorNames.empty()) {
        colorNames.emplace_back("", 0);
    }

    for (const auto &[name, index] : colorNames) {
        QString colorName = QString::fromStdString(name);
        const int colorIndex = index;
        if (!colorName.isEmpty()) {
            colorName = ": " + colorName;
        }

        // 修改颜色
        QAction *actionSetColor = menu.addAction(QIcon(QPixmap(":/icons/color.png")), tr("Set color") + colorName);
        actionSetColor->setObjectName("actionSetColor");
        actionSetColor->setData(colorIndex);

        // 修改颜色
        QAction *actionSetAutoColor = menu.addAction(QIcon(QPixmap(":/icons/color.png")), tr("Auto allocate color") + colorName);
        actionSetAutoColor->setObjectName("actionSetAutoColor");
        actionSetAutoColor->setData(colorIndex);
    }

    // 显示隐藏区域信息窗口
    QAction *actionToggleLayerInfo = menu.addAction(QIcon(QPixmap(":/icons/layer_info.png")), QObject::tr("show / hide layer information window"));
    actionToggleLayerInfo->setObjectName("actionToggleLayerInfo");

    const QAction *chosen = menu.exec(QCursor::pos());   // 阻塞直到菜单关闭
    if (chosen) {
        const QString name = chosen->objectName();
        if (name == "actionSetColor") {
            uiLayerTool->runSetColor(pos, chosen->data().toInt());
        } else if (name == "actionSetAutoColor") {
            uiLayerTool->setAutoColor(chosen->data().toInt());
        } else if (name == "actionToggleLayerInfo") {
            auto *layerInfoButton = imageController->findChild<QToolButton *>("layerInfoButton");
            if (layerInfoButton) {
                layerInfoButton->toggle();
                emit layerManager->moveLayer(uiLayerTool.get());
            }
        }
    }

    thiz_->runWorkaroundMaskCursor(Qt::ArrowCursor);   // 对应 always 的光标复位
}

// ==================================================
// 空白区域右键菜单
// ==================================================
void UiRoiFullImage::Impl::runMenu(const QPoint &pos) {
    const std::shared_ptr<LayerManager> layerManager = thiz_->layerManager_.lock();
    if (!layerManager || !thiz_->widget()) return;
    ImageController *imageController = layerManager->imageController();
    if (!imageController) return;
    const std::shared_ptr<Widget> widget = imageController->getWidget();
    if (!widget) return;

    // 延迟执行, 避免事件重入.
    // QTimer::singleShot(0, widget_, [this] {
    //
    //
    // });

    // 2. 获取ROI列表快照
    VList<std::shared_ptr<Roi>> rois0;
    {
        auto lock = hi_shared_lock(widget->rois0_);
        rois0 = widget->rois0_;
    }

    if (rois0.empty()) {
        // 没有要显示的菜单
        return;
    }

    // 3. 备份原始颜色
    std::map<std::weak_ptr<Roi>, QColor> oldColors;
    for (const std::shared_ptr<Roi> &roi0 : rois0) {
        oldColors[roi0] = roi0->color_;
    }
    // 颜色还原函数
    auto restoreColor = [=](bool useUpdate) {
        bool isChanged = false;
        for (const auto &item : oldColors) {
            auto roi0 = item.first.lock();
            const QColor &color = item.second;
            if (roi0 && roi0->color_ != color) {
                roi0->color_ = color;
                isChanged = true;
            }
        }
        if (isChanged && useUpdate)
            widget->updateRois(Widget::kFromConfigRois0);
        return isChanged;
    };

    // 4. 创建菜单
    QMenu menu(thiz_->widget());
    menu.setLayoutDirection(Qt::LeftToRight);
    QMenu *menuRois = menu.addMenu(QIcon(QPixmap(":/icons/remove.png")), QObject::tr("Remove the ROI"));
    menuRois->setObjectName("actionRemove");

    // 用QAction的data存对应的Roi弱指针, 不需要索引表
    for (const std::shared_ptr<Roi> &roi0 : rois0) {
        // 删除菜单处理
        const RoiFactory *roiFactory = UiRoi::getRoiFactory(roi0->roiType_);
        QAction *actionRemove = nullptr;
        if (roiFactory != nullptr) {
            actionRemove = menuRois->addAction(QIcon(QPixmap(roiFactory->iconFile_)),
                                               QObject::tr("%1: %2")
                                                   .arg(roiFactory->name_)
                                                   .arg(QString::fromStdString(roi0->text_)));
        } else {
            actionRemove = menuRois->addAction(QIcon(QPixmap(":/icons/remove.png")),
                                               QObject::tr("Unknown ROI type: %1")
                                                   .arg(QString::fromStdString(roi0->text_)));
        }
        actionRemove->setData(QVariant::fromValue(std::weak_ptr(roi0)));

        // hover高亮逻辑保留, 和原代码完全一致
        QObject::connect(actionRemove, &QAction::hovered, [&, widget, roi0] {
            bool changed = restoreColor(false);
            roi0->color_ = Qt::red;
            if (changed || true) {
                // 颜色变了肯定要刷新
                widget->updateRois(Widget::kFromConfigRois0);
            }
        });
    }

    // 5. 弹出菜单, exec阻塞直到关闭
    QAction *chosen = menu.exec(QCursor::pos());

    // 6. 处理选中的删除项: 弹出确认框, 删除ROI
    if (chosen && chosen->parentWidget() == menuRois) {
        auto wRoi0 = chosen->data().value<std::weak_ptr<Roi>>();
        auto roi0 = wRoi0.lock();
        if (roi0) {
            int res = 0;
            if (widget->hasEmptyAttitudes()) {
                res = QMessageBox::question(imageController, "",
                                            tr("Reference attitude variable was selected, but the set is empty.\n"
                                               "You may not see the ROI even which is configured here!\n\n"
                                               "Continue to remove the ROI (%1) anyway ?")
                                            .arg(QString::fromStdString(roi0->text_)));
            } else {
                res = QMessageBox::question(imageController, "", tr("Remove the ROI (%1)?")
                                            .arg(QString::fromStdString(roi0->text_)));
            }

            if (res == QMessageBox::Yes) {
                auto onScopeExit = layerManager->layerTools().scopedTriggerSource(Widget::kFromConfigRois0);
                widget->rois0_.remove(roi0);
                widget->updateRois(Widget::kFromConfigRois0);
            }
        }
    }

    // 7. 统一收尾: 还原颜色, 复位光标(对应原always块)
    restoreColor(true);
    thiz_->runWorkaroundMaskCursor(Qt::ArrowCursor);
}

void UiRoiFullImage::initialize() {
    const std::shared_ptr<LayerManager> layerManger = layerManager_.lock();
    if (!layerManger) return;
    const ImageController *imageController = layerManger->imageController();
    if (!imageController) return;

    impl_->eventHolder2_.clear();
    impl_->eventHolder2_ += connect(imageController, &ImageController::imageHover, [this](const QPointF &pos, bool isOn) {
        if (isOn) {
            const cv::Point2f &cvPos = qt2cv(pos);
            impl_->showPosition(&cvPos);
        } else {
            impl_->showPosition(nullptr);
        }
    });
}

void UiRoiFullImage::runInitialize() {
}

void UiRoiFullImage::runEdit() {
}

// ============================================================
// 总入口 handleEvent(由 LayerManager 单点事件过滤器调用)
//   m_mode == Initializing → handleInitEvents
//   m_mode == Editing      → 按 m_state 分发给各 handleXxx
// ============================================================
bool UiRoiFullImage::handleEvent(QEvent *event) {
    switch (m_state) {
        case FullImageState::Idle:            return handleMoveEvent(event);           // runMove / handleDraggingEventshandleDraggingEvents
        case FullImageState::DraggingMove:    return handleDraggingEvent(event);       // runMoving
        case FullImageState::WaitForBoxStart: return handleSelectImageArea(event);      // runSelectImageArea
        case FullImageState::DraggingBox:     return handleSelectingImageArea(event);   // runSelectingImageArea
        default:                              return false;
    }
}

// 调整中心点以避免缩放或移动出界
QPointF UiRoiFullImage::adjustZoomCenter(const QPointF &center, double zoom) {
    // 防止x移出边界
    double zoomHalfSize = 0.5 / zoom;
    QPointF zoomCenter = center;
    if (center.x() - zoomHalfSize < 0)
        zoomCenter.setX(zoomHalfSize);
    else if (zoomCenter.x() + zoomHalfSize > 1)
        zoomCenter.setX(1 - zoomHalfSize);
    // 防止y移出边界
    if (zoomCenter.y() - zoomHalfSize < 0)
        zoomCenter.setY(zoomHalfSize);
    else if (zoomCenter.y() + zoomHalfSize > 1)
        zoomCenter.setY(1 - zoomHalfSize);
    return zoomCenter;
}

bool UiRoiFullImage::isOnObject(const QPointF &pos, Qt::CursorShape &mouseDirection) {
    (void)pos; (void)mouseDirection;
    return true;
}

void UiRoiFullImage::Impl::showPosition(const cv::Point2f *pos) {
    const auto getZoom = [=] {
        QSizeF imageOriginalSize = thiz_->imageSize();
        QSizeF windowSize = thiz_->widget()->size();
        QRectF fullViewRect;     // 图像全图区域: 相对于窗口显示的位置和大小
        ::getZoomRect(imageOriginalSize,
            windowSize,
            cv2qt(this->data_->zoomCenter_),
            this->data_->zoom_,
            nullptr,
            nullptr,
            &fullViewRect);
        double zoom = (double)fullViewRect.width() / (double)imageOriginalSize.width() * 100;
        return fmt::format("{}={}%", tr("zoom"), (int)(zoom + 0.5));
    };

    const auto getText = [=] {
        if (pos == nullptr) {
            return getZoom();
        }

        std::string text = fmt::format("{}={:.3f}", tr("pos"), *pos);

        std::shared_ptr<Image> image = thiz_->getImage();
        if (!image) {
            return text;
        }
        cv::Mat mat = image->image_.get();
        if (mat.empty()) {
            return text;
        }
        // 亚像素坐标转变整数坐标
        int x = (int)pos->x;
        int y = (int)pos->y;
        int w = mat.cols;
        int h = mat.rows;

        text += fmt::format(", {}=[{},{}]", tr("image"), w, h);
        text += ", " + getZoom();

        if (x >= 0
            && x < w
            && y >= 0
            && y < h) {
            cv::Point p{ x,y };

            switch (mat.type()) {
                case CV_8UC1: {
                    // 单通道图像, 认为是8位灰度图
                    uint8_t gray = mat.at<uint8_t>({ x,y });
                    text += fmt::format(", {}= <font style='background-color:rgb({},{},{})'>&nbsp;&nbsp;&nbsp;&nbsp;</font> {}",
                        tr("gray"),
                        gray, gray, gray,
                        gray);
                    break;
                }
                case  CV_8UC3: {
                    // 3通道图像, 认为是24位BGR
                    const cv::Vec3b &v = mat.at<cv::Vec3b>({ x,y });
                    uint8_t b = v[0];
                    uint8_t g = v[1];
                    uint8_t r = v[2];
                    text += fmt::format(", rgb= <font style='background-color:rgb({},{},{})'>&nbsp;&nbsp;&nbsp;&nbsp;</font> [{},{},{}]",
                        r, g, b,
                        r, g, b);
                    break;
                }
                case CV_8UC4: {
                    // 4通道图像, 认为是32位BGRA
                    const cv::Vec4b &v = mat.at<cv::Vec4b>({ x,y });
                    uint8_t b = v[0];
                    uint8_t g = v[1];
                    uint8_t r = v[2];
                    uint8_t a = v[3];
                    text += fmt::format(", rgba= <font style='background-color:rgb({},{},{})'>&nbsp;&nbsp;&nbsp;&nbsp;</font> [{},{},{},{}]",
                        r, g, b,
                        r, g, b, a);
                    break;
                }
                default: break;
            }
        }

        return text;
    };

    std::string text = getText();
    thiz_->showStatusMessage(QString::fromStdString(text), 3000);
}