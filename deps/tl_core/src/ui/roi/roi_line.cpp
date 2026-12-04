#include "ui/roi/roi_line.h"
#include "ui/layer_manager.h"
#include "types/attitude.h"
#include "utils/log.h"
#include "utils/qt_utils.h"
#include "utils/cv_utils.h"
#include "utils/event_holder.h"

#include <QPainter>
#include <QKeyEvent>
#include <QStyleOption>


#define LINE_NO_DRAG_DISTANCE 3  // 不看做拖动的最小距离

AP_REGISTRATION{
    anypro::registration::class_<RoiLine>()
        .base<Roi>()
        .property("start", &RoiLine::start_)
        .property("end", &RoiLine::end_);
}

class UiRoiLine::Impl {
public:
    Impl(UiRoiLine *thiz) : thiz_(thiz) {}

    UiRoiLine                      *thiz_;
    std::shared_ptr<RoiLine>        data_;                      // 数据对象
    std::shared_ptr<QPointF>        movingStartPoint_;          // 初始移动起点
    std::shared_ptr<QRectF>         textRect_;                  // 文本显示的位置
    EventHolder                     eventHolder_;               // 数据绑定句柄

    // ---- 拖拽缓存 ----
    QPointF                         dragStartWidgetPos_;
    QPointF                         dragStartPos;         // runMove/runResize 按下时图像坐标
    cv::Point2f                     initialStart_;              // runMove 起点快照
    cv::Point2f                     initialEnd_;                // runMove 终点快照
    DataProperty<cv::Point2f>      *resizePoint_{nullptr};      // runResize 被拉伸的端点引用
    bool                            initIsSecondDrag_{false};   // 初始化中是否为第二次拖拽(点击模式后的拖拽)

    bool isOnHotSpot_text(const QPointF &pos) const;    // 落入标签文字上
    bool isOnHotSpot_start(const QPointF &pos) const;
    bool isOnHotSpot_end(const QPointF &pos) const;
    bool isOnBorder(const cv::Point2f &point) const;
    void showPosition();
};


static void roiInitTable(RoiLine *roi) {
    roi->cfgTable_->push_back({ "start", &roi->start_ });
    roi->cfgTable_->push_back({ "end",   &roi->end_ });
}

RoiLine::RoiLine()
    : Roi("line", Roi::kImageArea) {
    // 默认大小和位置
    roiInitTable(this);
    this->start_ = cv::Point2f(0, 0);
    this->end_ = cv::Point2f(ROI_DEFAULT_MIN_SIZE, ROI_DEFAULT_MIN_SIZE);
}

RoiLine::RoiLine(const RoiLine &right)
    : Roi(right) {
    roiInitTable(this);
    this->start_ = right.start_;
    this->end_ = right.end_;
}

cv::RotatedRect RoiLine::minAreaRect() const {
    // 构造一个1像素高度的直线区域
    cv::Point2f center = (this->start_ + this->end_) / 2;
    double radian = ::atan2(end_->y - start_->y, end_->x - start_->x);

    cv::Size2f size(cvDistance(start_, end_), 1);
    return cv::RotatedRect(center, size, radianToAngle(radian));
}

// 获取roi区域的图像(超出图像范围的部分, 使用patchBgra填充)
std::pair<cv::Mat, cv::RotatedRect> RoiLine::roiImage(const cv::Mat &inputImage, const cv::Scalar &patchBgra, bool tryInPlace, bool isMarginTransparent) const {
    return Roi::roiImage(inputImage, patchBgra, tryInPlace, isMarginTransparent);
}

// 获取姿态
Attitude RoiLine::getAttitude() const {
    Attitude ret;
    ret.score_ = 0;
    ret.radian_ = ::atan2(end_->y - start_->y, end_->x - start_->x); // 旋转角度
    ret.center_ = this->start_;
    return ret;
}

// 获取中心
cv::Point2f RoiLine::getCenter() const {
    return cv::Point2f((start_->x + end_->x) / 2.0f, (start_->y + end_->y) / 2.0f);
}

// 判断点是否在Roi区域之内
bool RoiLine::contains(const cv::Point2f &point) const {

    double radian = ::atan2(end_->y - start_->y, end_->x - start_->x);
    cv::Point2f center = (this->start_ + this->end_) / 2;

    cv::Size2f size(cvDistance(start_, end_), 1);
    cv::Rect2f rect{
        center.x - size.width / 2,
        center.y - size.height / 2,
        size.width,
        size.height
    };

    const cv::Point2f &pos = cvRotatedCoordinate(center, point, -radian);
    return rect.contains(pos);

}


// 从绑定的姿态位置的区域(从this Roi对象), 转成相对于图像的区域
std::shared_ptr<Roi> RoiLine::attitudeToImage(const Attitude *attitude) const {
    if (attitude == nullptr) {
        // 变量不存在
        return std::dynamic_pointer_cast<Roi>(const_cast<RoiLine *>(this)->shared_from_this());
    }
    else {
        std::shared_ptr<RoiLine> ret = std::make_shared<RoiLine>(*this);
        ret->detachAttitude(attitude);
        return ret;
    }
}

// 从相对于图像的区域, 转到绑定的姿态位置的区域get
std::shared_ptr<Roi> RoiLine::imageToAttitude(const Attitude *attitude) const {
    if (attitude == nullptr) {
        // 变量不存在
        return std::dynamic_pointer_cast<Roi>(const_cast<RoiLine *>(this)->shared_from_this());
    }
    else {
        std::shared_ptr<RoiLine> ret = std::make_shared<RoiLine>(*this);
        ret->attachAttitude(attitude);
        return ret;
    }
}

// 解绑姿态变量(从相对于姿态的坐标, 转成图像坐标)
void RoiLine::detachAttitude(const Attitude *attitude) {
    if (!attitude) return;
    this->start_ = cvAddAttitude(this->start_, *attitude);
    this->end_ = cvAddAttitude(this->end_, *attitude);
}

// 绑定姿态变量(从图像坐标, 转成相对于姿态的坐标)
void RoiLine::attachAttitude(const Attitude *attitude) {
    if (!attitude) return;
    this->start_ = cvRemoveAttitude(this->start_, *attitude);
    this->end_ = cvRemoveAttitude(this->end_, *attitude);
}

void RoiLine::paint(UiRoi &uiRoi, QPainter &qp, bool isFirstInGroup, bool isDrawHotSpot) {
    //QSizeF widgetSize = qp.clipBoundingRect().size();

    QPointF start = uiRoi.imageToWidget(cv2qt(start_));
    QPointF end = uiRoi.imageToWidget(cv2qt(end_));
    if (!qIsFinite(start)
        || !qIsFinite(end))
        return;

    double radian = ::atan2(end.y() - start.y(), end.x() - start.x());
    qreal lineLength = qDistance(start, end);
    start = qRotatedCoordinate(QPointF(0, 0), start, -radian);
    end = { start.x() + lineLength, start.y() }; // 躺平

    qp.save();
    qp.rotate(radian * 180 / M_PI);

    QSizeF widgetSize = qp.clipBoundingRect().size();
    LOG_DEBUG("osd paint rc = {}\n", widgetSize);

    const QColor &color = uiRoi.allocateColor(color_);

    // 画标签文字
    if (!this->text_->empty()) {
        QPen penText(color);
        qp.setPen(penText);
        QString text = QString::fromStdString(this->text_);
        QFont font = qp.font();

        // 评估文字大小
        int minFontSize = ROI_LABEL_FONT_MIN_SIZE;
        int maxFontSize = ROI_LABEL_FONT_MAX_SIZE;
        //int fontSize = maxFontSize;
        QRect textRect;
        while (minFontSize + 1 < maxFontSize) {
            int testFontSize = (minFontSize + maxFontSize) / 2;

            font.setPointSize(testFontSize);
            qp.setFont(font);
            const QFontMetrics &fm = qp.fontMetrics();
            textRect = fm.boundingRect(text);
            if (textRect.width() + 18 < lineLength) {
                minFontSize = testFontSize;
            }
            else {
                maxFontSize = testFontSize;
            }
        }
        LOG_DEBUG("textRect = {}", textRect);

        qreal roiLabelMargin = (lineLength - textRect.width());
        if (roiLabelMargin > ROI_LABEL_MARGIN)
            roiLabelMargin = ROI_LABEL_MARGIN;
        else if (roiLabelMargin < 0)
            roiLabelMargin = 0;

        QPointF point = { start.x() + roiLabelMargin, start.y() - textRect.height() - ROI_LABEL_MARGIN };
        QSize textSize = { textRect.width() + (int)roiLabelMargin, textRect.height() };
        textRect = QRect{ point.toPoint(), textSize };
        // 位置保存到roi对象
        UiRoiLine *roiLine = dynamic_cast<UiRoiLine *>(&uiRoi);
        if (roiLine != nullptr && isFirstInGroup) {
            if (roiLine->impl_->textRect_)
                *roiLine->impl_->textRect_ = textRect;
            else
                roiLine->impl_->textRect_ = std::make_shared<QRectF>(textRect);
        }

        LOG_DEBUG("textRect = {}", textRect);
        //qp.drawRect(textRect);
        uiRoi.drawHollowFont(qp, font, text, textRect, color);
        //qp.setClipRect(textRect, Qt::ClipOperation::IntersectClip);
    }

    uiRoi.drawArrow(qp, start, end, color);

    // 画热点
    if (isDrawHotSpot && this->isFirstInArray_ && !this->isRef_ && !uiRoi.isReadonly_) {
    }

    qp.restore();
}

bool RoiLine::equals(const Roi& other) const {
    RoiLine* otherLine = dynamic_cast<RoiLine*>(const_cast<Roi*>(&other));
    if (otherLine == nullptr) {
        return false;
    }
    return this->start_ == otherLine->start_ && this->end_ == otherLine->end_;
}

static std::shared_ptr<Roi> insureRoi(const std::shared_ptr<Roi> &roi) {
    if (roi) return roi;

    auto data = std::make_shared<RoiLine>();
    return data;
}


UiRoiLine::UiRoiLine(const std::shared_ptr<Roi> &roi)
    : UiRoi(insureRoi(roi))
    , impl_(new Impl(this)) {

    auto updateWidget = [=](BindingData::EventType eventType, const boost::any &eventValue, const boost::any &src) {
        impl_->data_->triggerEvent(eventType, eventValue, (src.empty() ? impl_->data_->triggerSource() : src));
        this->update();
    };

    impl_->data_ = std::dynamic_pointer_cast<RoiLine>(data_);
    impl_->eventHolder_ += bindDataToObject(static_cast<BindingData *>(this), static_cast<BindingData *>(&impl_->data_->start_), [=]() {}, updateWidget);
    impl_->eventHolder_ += bindDataToObject(static_cast<BindingData *>(this), static_cast<BindingData *>(&impl_->data_->end_), [=]() {}, updateWidget);
    impl_->eventHolder_ += bindDataToObject(static_cast<BindingData *>(this), static_cast<BindingData *>(&impl_->data_->color_), [=]() {}, updateWidget);
    impl_->eventHolder_ += bindDataToObject(static_cast<BindingData *>(this), static_cast<BindingData *>(&impl_->data_->text_), [=]() {}, updateWidget);
}

UiRoiLine::~UiRoiLine() {
    impl_->eventHolder_.clear();
}



bool UiRoiLine::isOnObject(const QPointF &pos, Qt::CursorShape &mouseDirection) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || layerManager->isLayerToolDisabled(this))
        return false;

    const auto &data = impl_->data_;
    if (data->hasEmptyAttitudes())
        return false;

    // 是否初始移动
    if (impl_->movingStartPoint_) {
        mouseDirection = Qt::OpenHandCursor;
    }
    // 判断是否落在起始位置
    else if (impl_->isOnHotSpot_start(pos)
        || impl_->isOnHotSpot_end(pos)) {
        mouseDirection = Qt::OpenHandCursor;
    }
    // 判断是否落在线段区域
    else if (impl_->isOnBorder(qt2cv(pos))) {
        mouseDirection = Qt::SizeAllCursor;
    }
    else if (impl_->isOnHotSpot_text(pos)) {
        mouseDirection = Qt::IBeamCursor;
    }
    else {
        mouseDirection = Qt::ArrowCursor;
        return false;
    }
    return true;
}

void UiRoiLine::paint(QPainter &qp, bool isDrawHotSpot) {
    if (!impl_->data_ || !impl_->data_->isInitialized_)
        return;
    const std::vector<std::shared_ptr<Roi>> &rois = impl_->data_->getExtRoiByAttitude();

    bool isFirst = true;
    for (const std::shared_ptr<Roi> &roi : rois) {
        // (优化) 借用下本对象, 临时替换克隆对象的数据
        auto layerTool = this->data_;
        this->data_ = roi;
        OnScopeExit onScopeExit([&] {this->data_ = layerTool; });

        // 绘画本组roi
        roi->isFirstInArray_ = isFirst;
        roi->paint(*this, qp,
            isFirst,
            (isFirst ? (isDrawHotSpot && !impl_->movingStartPoint_) : false));
        isFirst = false;
    }
}

bool UiRoiLine::Impl::isOnHotSpot_start(const QPointF &pos) const {
    qreal r = thiz_->widgetToImage(ROI_HOTSPOT_RADIUS + ROI_MASK_MARGIN);
    if (qDistance2(pos, cv2qt(data_->start_)) <= r * r)
        return true;
    else
        return false;
}

bool UiRoiLine::Impl::isOnHotSpot_end(const QPointF &pos) const {
    qreal r = thiz_->widgetToImage(ROI_HOTSPOT_RADIUS + ROI_MASK_MARGIN);
    if (qDistance2(pos, cv2qt(data_->end_)) <= r * r)
        return true;
    else
        return false;
}

bool UiRoiLine::Impl::isOnHotSpot_text(const QPointF &pos) const {

    if (!this->textRect_)
        return false;

    const auto &data = this->data_;
    // 注意 textRect_ 相对于窗口的旋转后的坐标

    // 相对于窗口摆正后的坐标
    double radian = ::atan2(data_->end_->y - data_->start_->y, data_->end_->x - data_->start_->x);
    QPointF textPos = qRotatedCoordinate(QPointF(0, 0), this->textRect_->topLeft(), radian);
    // 相对于原图摆正后的坐标
    textPos = thiz_->widgetToImage(textPos);

    // 相对于roi摆正后的坐标
    textPos = qRotatedCoordinate(cv2qt(data->start_), textPos, -radian);

    QPointF pos2 = qRotatedCoordinate(cv2qt(data->start_), pos, -radian);
    QRectF rextRect = { textPos, thiz_->widgetToImage(this->textRect_->size()) };

    LOG_DEBUG("textRect_ = {}, {}, {}", rextRect, pos, pos2);
    LOG_DEBUG("rextRect.isOnObject(pos) = {}", rextRect.contains(pos2));

    if (rextRect.contains(pos2))
        return true;

    return false;
}

// 判断点是否在Roi区域之内
bool UiRoiLine::Impl::isOnBorder(const cv::Point2f &point) const {

    double hotSpotRadius = thiz_->widgetToImage(ROI_HOTSPOT_RADIUS + ROI_MASK_MARGIN);
    double radian = ::atan2(data_->end_->y - data_->start_->y, data_->end_->x - data_->start_->x);
    cv::Point2f center = (data_->start_ + data_->end_) / 2;

    cv::Size2f size(cvDistance(data_->start_, data_->end_), hotSpotRadius);
    cv::Rect2f rect{
        center.x - size.width / 2,
        center.y - size.height / 2,
        size.width,
        size.height
    };

    const cv::Point2f &pos = cvRotatedCoordinate(center, point, -radian);

    return rect.contains(pos);

}

void UiRoiLine::Impl::showPosition() {
    std::string text = fmt::format("start={:.3f}, end={:.3f}",
        data_->start_,
        data_->end_);

    thiz_->showStatusMessage(QString::fromStdString(text), 3000);
}

// ==================================================
// 接口1: 新建直线ROI初始化流程(对应原Promise版本runInitialize)
// 流程: 点击确定起点 → 拖拽拉终点 → 释放完成进入编辑
// ==================================================
void UiRoiLine::runInitialize() {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return;

    run_mode_ = RunMode::Init;
    m_state = LineState::WaitForStartPoint;
    this->widget()->grabMouse(Qt::CrossCursor);

    impl_->data_->start_ = cv::Point2f(0, 0);
    impl_->data_->end_   = cv::Point2f(0, 0);
    impl_->movingStartPoint_ = std::make_shared<QPointF>(cv2qt(impl_->data_->start_));
    layerManager->setFocusedLayerTool(this);
    impl_->initIsSecondDrag_ = false;
}

// ============================================================
// handleInitEvents: 初始化事件分发(三段式状态机)
//   WaitForStartPoint → Dragging → (距离<3 → WaitForEndPoint → 二次 Dragging) → finishInit
//   非左键在 Press 时 cancelInit
// ============================================================
bool UiRoiLine::handleInitEvents(QEvent *event) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return false;

    switch (m_state) {
        // 等待左键点击
        case LineState::WaitForStartPoint: {
            if (event->type() == QEvent::HoverMove || event->type() == QEvent::MouseMove) {
                const QPointF &pos = widgetToImage(getMousePos(event));
                {
                    auto onScopeExit = this->data_->scopedTriggerSource(Widget::kFromConfigRois);
                    impl_->data_->start_ = qt2cv(pos);
                    impl_->data_->end_ = qt2cv(pos);
                }
                this->update();
                // 设定移动中的顶点
                this->widget()->setCursor(Qt::CrossCursor);
                return true;
            }
            if (event->type() == QEvent::MouseButtonPress) {
                const auto *mouseEvent = dynamic_cast<QMouseEvent *>(event);
                if (!mouseEvent) return true;

                if (mouseEvent->buttons().testFlag(Qt::LeftButton)) {
                    // 检测鼠标位置落在控件之内
                    QPoint pos = getMousePos(event);
                    bool isOnWidget = this->widget()->rect().contains(pos);
                    if (!isOnWidget) return false;

                    {
                        auto onScopeExit = this->data_->scopedTriggerSource(Widget::kFromConfigRois);
                        impl_->movingStartPoint_ = std::make_shared<QPointF>(widgetToImage(mouseEvent->pos()));
                        impl_->data_->isInitialized_ = true;
                    }
                    this->widget()->setCursor(Qt::SizeFDiagCursor);
                    impl_->showPosition();
                    this->update();
                    m_state = LineState::Dragging;
                    impl_->initIsSecondDrag_ = false;
                } else {
                    // 非左键 → 取消 ROI
                    cancelInit();
                }
                return true;
            }
            return false;
        }

        case LineState::Dragging: {
            if (event->type() == QEvent::HoverMove || event->type() == QEvent::MouseMove) {
                const QPointF &pos = widgetToImage(getMousePos(event));
                // 设定移动中的顶点
                {
                    auto onScopeExit = this->data_->scopedTriggerSource(Widget::kFromConfigRois);
                    impl_->data_->end_ = qt2cv(pos);
                }
                impl_->showPosition();
                this->update();
                return true;
            }
            if (event->type() == QEvent::MouseButtonPress ||
                event->type() == QEvent::MouseButtonRelease ||
                event->type() == QEvent::MouseButtonDblClick) {
                const auto *mouseEvent = dynamic_cast<QMouseEvent *>(event);
                if (!mouseEvent) return false;

                QPointF pos = widgetToImage(mouseEvent->pos());
                {
                    auto onScopeExit = this->data_->scopedTriggerSource(Widget::kFromConfigRois);
                    impl_->data_->end_ = qt2cv(pos);
                }

                // 默认当作 "点击起点 -> 拖出直线"处理
                // 如果"拖出直线"的距离过短, 当作"点击起点 -> 点击终点"处理
                if (event->type() == QEvent::MouseButtonRelease) {
                    float distance = cvDistance(impl_->data_->start_, impl_->data_->end_);
                    LOG_DEBUG("distance = {}", distance);
                    if (distance < LINE_NO_DRAG_DISTANCE) {
                        impl_->showPosition();
                        this->update();
                        m_state = LineState::WaitForEndPoint;
                        this->widget()->setCursor(Qt::CrossCursor);
                        return true;
                    }
                }
                // 二次拖拽或非 Release 事件: 直接完成
                impl_->showPosition();
                this->update();
                finishInit();
                return true;
            }
            return false;
        }

        case LineState::WaitForEndPoint: {
            if (event->type() == QEvent::HoverMove || event->type() == QEvent::MouseMove) {
                const QPointF &pos = widgetToImage(getMousePos(event));
                {
                    auto onScopeExit = this->data_->scopedTriggerSource(Widget::kFromConfigRois);
                    impl_->data_->end_ = qt2cv(pos);
                }
                impl_->showPosition();
                this->update();
                // 设定移动中的顶点
                this->widget()->setCursor(Qt::CrossCursor);
                return true;
            }
            if (event->type() == QEvent::MouseButtonPress) {
                const auto *mouseEvent = dynamic_cast<QMouseEvent *>(event);
                if (!mouseEvent) return false;

                if (mouseEvent->buttons().testFlag(Qt::LeftButton)) {
                    // 检测鼠标位置落在控件之内
                    QPoint pos = getMousePos(event);
                    bool isOnWidget = this->widget()->rect().contains(pos);
                    if (!isOnWidget) return true;

                    this->widget()->setCursor(Qt::SizeFDiagCursor);
                    impl_->showPosition();
                    this->update();
                    m_state = LineState::Dragging;
                    impl_->initIsSecondDrag_ = true;
                } else {
                    cancelInit();
                }
                return true;
            }
            return false;
        }

        default: {
            return false;
        }
    }
}

// ============================================================
// finishInit: 创建成功兜底
//   触发: Dragging 阶段 Release/Press/DblClick(距离足够 或 二次拖拽)
//   动作: movingStartPoint_.reset + releaseMouse + Arrow + clearFocus
//         + clearInitialingTask + triggerEvent(kInit) + runWorkaroundMaskCursor
//         + runEdit() 进入编辑态
// ============================================================
void UiRoiLine::finishInit() {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return;

    impl_->movingStartPoint_.reset();
    this->widget()->releaseMouse();
    this->widget()->setCursor(Qt::ArrowCursor);
    layerManager->setFocusedLayerTool(nullptr);
    layerManager->clearInitialingTask();

    this->triggerEvent(BindingData::kInit);
    this->runWorkaroundMaskCursor(Qt::ArrowCursor);

    this->runEdit();
}

// ============================================================
// cancelInit: 创建失败兜底
//   触发: WaitForStartPoint / WaitForEndPoint 阶段按下非左键
//   动作: movingStartPoint_.reset + releaseMouse + Arrow + clearFocus
//         + clearInitialingTask + remove(this)
// ============================================================
void UiRoiLine::cancelInit() {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return;

    impl_->movingStartPoint_.reset();
    this->widget()->releaseMouse();
    this->widget()->setCursor(Qt::ArrowCursor);
    layerManager->setFocusedLayerTool(nullptr);
    layerManager->clearInitialingTask();
    layerManager->remove(this);

    run_mode_ = RunMode::Idle;
    m_state = LineState::Idle;
}

void UiRoiLine::runEdit() {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return;

    run_mode_ = RunMode::Edit;
    m_state = LineState::Idle;
    this->widget()->setCursor(Qt::ArrowCursor);
}

// ============================================================
// handleEditEvents: 编辑态事件分发(Idle 主循环命中分派)
// ============================================================
bool UiRoiLine::handleEditEvents(QEvent *event) {
    if (data_->isRef_ || this->isReadonly_) return false;
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return false;

    if (event->type() == QEvent::HoverMove || event->type() == QEvent::MouseMove) {
        const QPointF &pos = widgetToImage(getMousePos(event));
        // 判断是否落在圆周区域(先判断圆周避免缩放到很小没法再放大)
        Qt::CursorShape mouseDirection = Qt::ArrowCursor;
        if (isOnObject(pos, mouseDirection)) {
            this->widget()->setCursor(mouseDirection);
        } else {
            this->widget()->setCursor(Qt::ArrowCursor);
        }
        return true;
    }

    if (event->type() == QEvent::MouseButtonPress) {
        if (getData()->hasEmptyAttitudes())
            return true; // 空姿态就不要操作了

        QMouseEvent *mouseEvent = dynamic_cast<QMouseEvent *>(event);
        if (!mouseEvent) return true;

        // 获取姿态调整后的位置
        const std::shared_ptr<RoiLine> &data = impl_->data_;
        QPointF pos = widgetToImage(mouseEvent->pos());

        // 判断是否落在两头的点上
        Qt::CursorShape mouseDirection;
        if (mouseEvent->buttons().testFlag(Qt::RightButton)) {
            if (this->isOnObject(pos, mouseDirection)) {
                runContextMenu(mouseEvent->pos(), {});
                return true;
            }
        }
        else if (mouseEvent->buttons().testFlag(Qt::LeftButton)) {
            if (impl_->isOnHotSpot_start(pos)) {
                runResize(impl_->data_->start_);
                return true;
            }
            else if (impl_->isOnHotSpot_end(pos)) {
                runResize(impl_->data_->end_);
                return true;
            }
            else if(impl_->isOnHotSpot_text(pos)) {
                layerManager->setFocusedLayerTool(this);
                runModifyText(mouseEvent->pos());
                layerManager->setFocusedLayerTool(nullptr);
                m_state = LineState::Idle;
                return true;
            }
            else if (this->isOnObject(pos, mouseDirection)) {
                runMove(pos);
                return true;
            }
        }

        this->widget()->setCursor(Qt::ArrowCursor);
        return false;
    }

    return false;
}

void UiRoiLine::runMove(const QPointF &startPos) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return;

    impl_->dragStartPos  = startPos;
    impl_->initialStart_ = impl_->data_->start_;
    impl_->initialEnd_   = impl_->data_->end_;
    m_state = LineState::DraggingMove;

    layerManager->setFocusedLayerTool(this);
    this->widget()->grabMouse(Qt::SizeAllCursor);
}

// ============================================================
// handleMove: 平移拖拽事件处理
//   MouseMove: start = initStart + diff, end = initEnd + diff, notifyMove
//   Release:  收尾 releaseMouse + notifyMove, 回到 Idle
// ============================================================
bool UiRoiLine::handleMoveEvent(QEvent *event) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return false;

    if (event->type() == QEvent::MouseMove) {
        QMouseEvent *mouseEvent = dynamic_cast<QMouseEvent *>(event);
        if (!mouseEvent) return false;

        const QPointF &pos = widgetToImage(mouseEvent->pos());
        const cv::Point2f &diff = qt2cv(pos - impl_->dragStartPos);
        {
            auto onScopeExit = this->data_->scopedTriggerSource(Widget::kFromConfigRois);
            impl_->data_->start_ = impl_->initialStart_ + diff;
            impl_->data_->end_   = impl_->initialEnd_ + diff;
        }
        layerManager->notifyMove(this);
        impl_->showPosition();
        this->update();
        return true;
    }

    if (event->type() == QEvent::MouseButtonRelease) {
        this->widget()->releaseMouse();
        layerManager->notifyMove(this);
        layerManager->setFocusedLayerTool(nullptr);
        m_state = LineState::Idle;
        return true;
    }

    return false;
}

void UiRoiLine::runResize(DataProperty<cv::Point2f> &resizePoint) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return;

    m_state = LineState::DraggingResize;
    impl_->resizePoint_ = &resizePoint;

    layerManager->setFocusedLayerTool(this);
    this->widget()->grabMouse(Qt::OpenHandCursor);
}

// ============================================================
// handleResize: 端点拉伸事件处理
//   MouseMove: 直接把被拉伸端点赋值为当前鼠标位置, notifyMove
//   Release:  收尾 releaseMouse + notifyMove, 回到 Idle
// ============================================================
bool UiRoiLine::handleResizeEvent(QEvent *event) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return false;

    if (event->type() == QEvent::MouseMove) {
        const auto *mouseEvent = dynamic_cast<QMouseEvent *>(event);
        if (!mouseEvent) return false;

        auto onScopeExit = this->data_->scopedTriggerSource(Widget::kFromConfigRois);

        // 获取姿态调整后的位置
        //const std::shared_ptr<Attitude> &attitude = impl_->data_->getAttitude0();
        const std::shared_ptr<RoiLine> &data = impl_->data_;
        // 拉伸时中心点不动, 简单器件, 采用相对于中心点的坐标判断
        QPointF pos = widgetToImage(mouseEvent->pos());

        // 转换为不含姿态调整的位置
        *impl_->resizePoint_ = qt2cv(pos);

        layerManager->notifyMove(this);
        impl_->showPosition();
        this->update();
        return true;
    }
    if (event->type() == QEvent::MouseButtonRelease) {
        impl_->showPosition();
        this->update();
        this->widget()->releaseMouse();
        layerManager->notifyMove(this);
        layerManager->setFocusedLayerTool(nullptr);
        impl_->resizePoint_ = nullptr;
        m_state = LineState::Idle;
        return true;
    }

    return false;
}

// 右键菜单
void UiRoiLine::runContextMenu(const QPointF &mousePos, const std::function<void(QMenu *, const FnAddMenu &)> &onMenuCreated) {

    UiRoi::runContextMenu(mousePos, [=](QMenu* menu, const FnAddMenu& addMenu) {
        // 显示线段信息
        QAction* actionMeasure = menu->addAction(QIcon(QPixmap(":/icons/measure.png")), UiRoiLine::tr("Segment measure"));
        actionMeasure->setObjectName("actionMeasure");
        addMenu(actionMeasure, [=] {
            QStringList texts;
            texts << UiRoiLine::tr("Line Segment measurement:");
            texts << QString(UiRoiLine::tr("Line start: ") + "X=%1, Y=%2")
                .arg(impl_->data_->start_->x, 0, 'f', 2).arg(impl_->data_->start_->y, 0, 'f', 2);
            texts << QString(UiRoiLine::tr("Line end: ") + "X=%1, Y=%2")
                .arg(impl_->data_->end_->x, 0, 'f', 2).arg(impl_->data_->end_->y, 0, 'f', 2);
            texts << QString(UiRoiLine::tr("Line length: ") + "%1")
                .arg(cv::norm(impl_->data_->start_ - impl_->data_->end_), 0, 'f', 2);
            texts << QString(UiRoiLine::tr("Line angle: ") + "%1")
                .arg(std::atan2(impl_->data_->end_->y - impl_->data_->start_->y,
                    impl_->data_->end_->x - impl_->data_->start_->x) * 180.0 / CV_PI, 0, 'f', 2);

            runDispText(texts);
        });

        // 允许继承者定制菜单
        if (onMenuCreated)
            onMenuCreated(menu, addMenu);
    });

}