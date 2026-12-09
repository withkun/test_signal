#include "ui/roi/roi_ellipse.h"
#include "ui/layer_manager.h"
#include "types/attitude.h"
#include "utils/log.h"
#include "utils/qt_utils.h"
#include "utils/cv_utils.h"
#include "utils/event_holder.h"

#include <QPainter>
#include <QKeyEvent>


AP_REGISTRATION{
    anypro::registration::class_<RoiEllipse>()
        .base<Roi>()
        .property("radian", &RoiEllipse::radian_)
        .property("center", &RoiEllipse::center_)
        .property("xRadius", &RoiEllipse::xRadius_)
        .property("yRadius", &RoiEllipse::yRadius_);
}

class UiRoiEllipse::Impl {
public:
    Impl(UiRoiEllipse *thiz) : thiz_(thiz) {}

    UiRoiEllipse                   *thiz_;
    std::shared_ptr<RoiEllipse>     data_;                      // 数据对象
    std::shared_ptr<QPointF>        movingStartPoint_;          // 初始移动起点
    std::shared_ptr<QRectF>         textRect_;                  // 文本显示的位置
    EventHolder                     eventHolder_;               // 数据绑定句柄

    // 拖拽起始位置与属性快照(供各子状态使用)
    cv::Point2f                     initialCenter_;             //
    double                          initialRadian_{0};          //
    double                          initialXRadius_{0};         //
    double                          initialYRadius_{0};         //
    Qt::CursorShape                 mouseDirection_{Qt::ArrowCursor}; // 边框命中方向(runResize 无参参数)

    bool isOnHotSpot_text(const QPointF &pos) const;            // 是否落入标签文字上
    bool isOnHotSpot_rotate(const QPointF &pos) const;
    bool isOnHotSpot_center(const QPointF &pos) const;
    bool isOnBorder(const QPointF &pos, float *radian) const;

    void showPosition();
};

// 圆周位置转成鼠标图标呈现的角度
static Qt::CursorShape radianToDirection(double radian) {
    radian = radianToNormalRadian(radian);
#if 0
    if (radian < M_PI / 8)
        return Qt::SizeHorCursor; // ↔
    else if (radian < M_PI * 3 / 8)
        return Qt::SizeFDiagCursor; // ⤡
    else if (radian < M_PI * 5 / 8)
        return Qt::SizeVerCursor; // ↕
    else if (radian < M_PI * 7 / 8)
        return Qt::SizeBDiagCursor; // ⤢
    else if (radian < M_PI * 9 / 8)
        return Qt::SizeHorCursor; // ↔
    else if (radian < M_PI * 11 / 8)
        return Qt::SizeFDiagCursor; // ⤡
    else if (radian < M_PI * 13 / 8)
        return Qt::SizeVerCursor; // ↕
    else if (radian < M_PI * 15 / 8)
        return Qt::SizeBDiagCursor; // ⤢
    else
        return Qt::SizeHorCursor; // ↔
#else
    if (radian < M_PI / 4)
        return Qt::SizeHorCursor; // ↔
    else if (radian < M_PI * 3 / 4)
        return Qt::SizeVerCursor; // ↕
    else if (radian < M_PI * 5 / 4)
        return Qt::SizeHorCursor; // ↔
    else if (radian < M_PI * 7 / 4)
        return Qt::SizeVerCursor; // ↕
    else
        return Qt::SizeHorCursor; // ↔
#endif
}


static void roiInitTable(RoiEllipse *roi) {
    roi->cfgTable_->push_back({ "center",  &roi->center_ });
    roi->cfgTable_->push_back({ "radian",  &roi->radian_ });
    roi->cfgTable_->push_back({ "xRadius", &roi->xRadius_ });
    roi->cfgTable_->push_back({ "yRadius", &roi->yRadius_ });
}

RoiEllipse::RoiEllipse()
    : Roi("ellipse", Roi::kImageArea) {
    roiInitTable(this);
    // 默认大小和位置
    this->radian_ = (0);
    this->center_ = cv::Point2f(0, 0);
    this->xRadius_ = (ROI_DEFAULT_VISIABLE_RECT.width() / 2);
    this->yRadius_ = (ROI_DEFAULT_VISIABLE_RECT.width() / 3);
}

RoiEllipse::RoiEllipse(const RoiEllipse &right)
    : Roi(right) {
    roiInitTable(this);
    this->center_ = right.center_;
    this->radian_ = right.radian_;
    this->xRadius_ = right.xRadius_;
    this->yRadius_ = right.yRadius_;
}

cv::RotatedRect RoiEllipse::minAreaRect() const {
    return cv::RotatedRect(this->center_, cv::Size2f(xRadius_ * 2, yRadius_ * 2), radianToAngle(radian_));
}

// 获取roi区域的图像(超出图像范围的部分, 使用patchBgra填充)
std::pair<cv::Mat, cv::RotatedRect> RoiEllipse::roiImage(const cv::Mat &inputImage, const cv::Scalar &patchBgra, bool tryInPlace, bool isMarginTransparent) const {
    const cv::RotatedRect &rect = minAreaRect();

    auto ret = cvGetCroppedImage(
        inputImage,
        rect,
        patchBgra,
        (tryInPlace || isMarginTransparent) // 补充边界透明时, 一定可以先在原图上构建而不影响原图
    );
    auto cropped = ret.first;

    if (cropped.empty() || !isMarginTransparent)
        return ret;

    if (cropped.channels() == 1) {
        cv::cvtColor(cropped, cropped, cv::COLOR_GRAY2BGRA);
    }
    else if (cropped.channels() == 3) {
        cv::cvtColor(cropped, cropped, cv::COLOR_BGR2BGRA);
    }

    cv::Mat transparentImage(cropped.size(), CV_8UC4, cv::Scalar(0, 0, 0, 0));

    // 定义椭圆参数
    cv::Point center(cropped.cols / 2, cropped.rows / 2);
    cv::Size axes(cropped.cols / 2, cropped.rows / 2);
    double angle = 0;
    cv::Scalar color(255, 255, 255, 255); // 填充颜色, 白色
    int thickness = -1; // 填充椭圆

    // 在透明图像上绘制椭圆
    cv::ellipse(transparentImage, center, axes, angle, 0, 360, color, thickness);

    // 将原始图像与透明图像进行按位与操作, 获取椭圆区域内的图像
    cv::Mat bitWised;
    cv::bitwise_and(cropped, transparentImage, bitWised);

    // 将椭圆区域内的图像与透明图像进行混合, 将椭圆区域外的部分用透明色填充
    //cv::Mat resultImage;
    //cv::addWeighted(bitWised, 1.0, transparentImage, 0.0, 0, resultImage);

    return { bitWised, ret.second };
}

// 获取姿态
Attitude RoiEllipse::getAttitude() const {
    Attitude ret;
    ret.score_ = 0;
    ret.radian_ = this->radian_;
    ret.center_ = this->center_;
    return ret;
}

// 获取中心
cv::Point2f RoiEllipse::getCenter() const {
    return this->center_;
}


// 判断点是否在Roi区域之内
bool RoiEllipse::contains(const cv::Point2f &point) const {
    const cv::Point2f &pos = cvRotatedCoordinate(center_, point, -radian_);
    return cvPointInEllipse(pos, center_, xRadius_, yRadius_);
}


// 从绑定的姿态位置的区域(从this Roi对象), 转成相对于图像的区域
std::shared_ptr<Roi> RoiEllipse::attitudeToImage(const Attitude *attitude) const {
    if (attitude == nullptr) {
        // 变量不存在
        return std::dynamic_pointer_cast<Roi>(const_cast<RoiEllipse *>(this)->shared_from_this());
    }
    else {
        std::shared_ptr<RoiEllipse> ret = std::make_shared<RoiEllipse>(*this);
        ret->detachAttitude(attitude);
        return ret;
    }
}

// 从相对于图像的区域, 转到绑定的姿态位置的区域
std::shared_ptr<Roi> RoiEllipse::imageToAttitude(const Attitude *attitude) const {
    if (attitude == nullptr) {
        // 变量不存在
        return std::dynamic_pointer_cast<Roi>(const_cast<RoiEllipse *>(this)->shared_from_this());
    }
    else {
        std::shared_ptr<RoiEllipse> ret = std::make_shared<RoiEllipse>(*this);
        ret->attachAttitude(attitude);
        return ret;
    }
}

// 解绑姿态变量(从相对于姿态的坐标, 转成图像坐标)
void RoiEllipse::detachAttitude(const Attitude *attitude) {
    if (!attitude) return;
    this->center_ = cvAddAttitude(this->center_, *attitude);
    this->radian_ = this->radian_ + attitude->radian_;
}

// 绑定姿态变量(从图像坐标, 转成相对于姿态的坐标)
void RoiEllipse::attachAttitude(const Attitude *attitude) {
    if (!attitude) return;
    this->center_ = cvRemoveAttitude(this->center_, *attitude);
    this->radian_ = this->radian_ - attitude->radian_;
}

void RoiEllipse::paint(UiRoi &uiRoi, QPainter &qp, bool isFirstInGroup, bool isDrawHotSpot) {
    //QSizeF widgetSize = qp.clipBoundingRect().size();
    QPointF center = uiRoi.imageToWidget(cv2qt(center_));
    double rx = uiRoi.imageToWidget(xRadius_);
    double ry = uiRoi.imageToWidget(yRadius_);

    if (!qIsFinite(center)
        || !qIsFinite(rx)
        || !qIsFinite(ry))
        return;

    qp.setRenderHints(QPainter::Antialiasing);
    qp.save();
    qp.rotate(radian_ * 180 / M_PI);

    center = qRotatedCoordinate(QPointF(0, 0), center, -radian_);
    LOG_DEBUG("center = {}, {}\n", center, center);

    const QColor &color = uiRoi.allocateColor(color_);

    // 画椭圆
    qreal lineWidth = ROI_LINE_WIDTH;
    QPen pen;
    uiRoi.setPenStyle(&pen, color, lineWidth);
    pen.setCapStyle(Qt::PenCapStyle::RoundCap);
    pen.setJoinStyle(Qt::PenJoinStyle::RoundJoin);
    qp.setPen(pen);
    qp.drawEllipse(center, rx, ry);

    // 画中间十字
    QColor color1;
    qreal lightness = color.lightnessF();
    lightness = lightness + (1 - lightness) * 0.5;
    color1.setHslF(color.hslHueF(), color.hslSaturationF(), lightness, color.alphaF());

    QPen pen1;
    uiRoi.setPenStyle(&pen1, color1, ROI_LINE_WIDTH);
    pen1.setStyle(Qt::PenStyle::DotLine);
    pen1.setCapStyle(Qt::PenCapStyle::RoundCap);
    pen1.setJoinStyle(Qt::PenJoinStyle::RoundJoin);
    qp.setPen(pen1);
    qp.drawLine(center.x() - rx, center.y(),
                center.x() + rx, center.y());

    QPen pen3;
    uiRoi.setPenStyle(&pen3, color1, ROI_LINE_WIDTH_THINE);//粗线
    pen3.setStyle(Qt::PenStyle::DotLine);
    pen3.setCapStyle(Qt::PenCapStyle::RoundCap);
    pen3.setJoinStyle(Qt::PenJoinStyle::RoundJoin);
    qp.setPen(pen3);
    qp.drawLine(center.x(), center.y() - ry,
                center.x(), center.y() + ry);

    // 画箭头方向
    uiRoi.drawArrow(qp,
        QPointF{ center.x() + rx - ROI_ARROW_LEN, center.y() },
        QPointF{ center.x() + rx, center.y() },
        color1);

    // 画热点
    if (isDrawHotSpot && this->isFirstInArray_ && !this->isRef_ && !uiRoi.isReadonly_) {
        QColor color2;
        qreal lightness = color.lightnessF();
        lightness = lightness * 0.9;
        color2.setHslF(color.hslHueF(), color.hslSaturationF(), lightness, color.alphaF());

        QBrush brush2(color2);
        QPen pen2;
        uiRoi.setPenStyle(&pen2, color2, lineWidth);
        qp.setPen(pen2);
        qp.setBrush(brush2);
        qreal radius = ROI_HOTSPOT_RADIUS;
        qp.drawEllipse(center, radius, radius);

        // 计算切线为-45度角时的x,y值
        double x = rx * rx / sqrt(rx * rx + ry * ry);
        double y = ry * ry / sqrt(rx * rx + ry * ry);

        QPointF rotateCenter = { center.x() + x,
                                 center.y() - y };
        uiRoi.drawRotateHandler(qp, rotateCenter, color2);
    }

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
            if (textRect.width() + 18 < rx * 2
                && textRect.height() + 4 < rx * 2) {
                minFontSize = testFontSize;
            }
            else {
                maxFontSize = testFontSize;
            }
        }
        LOG_DEBUG("textRect = {}", textRect);

        QPointF point = { center.x() + rx - ROI_LABEL_MARGIN * 2 - textRect.width(), center.y() - textRect.height() / 2 };
        QSize textSize = { textRect.width() + 8, textRect.height() };
        textRect = QRect{ point.toPoint(), textSize };
        // 位置保存到roi对象
        UiRoiEllipse *roiEllipse = dynamic_cast<UiRoiEllipse *>(&uiRoi);
        if (roiEllipse != nullptr && isFirstInGroup) {
            if (roiEllipse->impl_->textRect_)
                *roiEllipse->impl_->textRect_ = textRect;
            else
                roiEllipse->impl_->textRect_ = std::make_shared<QRectF>(textRect);
        }

        LOG_DEBUG("textRect = {}", textRect);
        //qp.drawRect(textRect);
        uiRoi.drawHollowFont(qp, font, text, textRect, color);
        //qp.setClipRect(textRect, Qt::ClipOperation::IntersectClip);
    }

    qp.restore();
}

bool RoiEllipse::equals(const Roi& other) const {
    RoiEllipse* otherEllipse = dynamic_cast<RoiEllipse*>(const_cast<Roi*>(&other));
    if (otherEllipse == nullptr) {
        return false;
    }

    return this->radian_ == otherEllipse->radian_
        && this->center_ == otherEllipse->center_
        && this->xRadius_ == otherEllipse->xRadius_
        && this->yRadius_ == otherEllipse->yRadius_;
}

static std::shared_ptr<Roi> insureRoi(const std::shared_ptr<Roi> &roi) {
    if (roi) return roi;

    auto data = std::make_shared<RoiEllipse>();
    return data;
}


UiRoiEllipse::UiRoiEllipse(const std::shared_ptr<Roi> &roi)
    : UiRoi(insureRoi(roi))
    , impl_(new Impl(this)) {

    auto updateWidget = [=](BindingData::EventType eventType, const boost::any &eventValue, const boost::any &src) {
        impl_->data_->triggerEvent(eventType, eventValue, (src.empty() ? impl_->data_->triggerSource() : src));
        this->update();
    };

    impl_->data_ = std::dynamic_pointer_cast<RoiEllipse>(data_);
    impl_->eventHolder_ += bindDataToObject(static_cast<BindingData *>(this), static_cast<BindingData *>(&impl_->data_->center_), [=]() {}, updateWidget);
    impl_->eventHolder_ += bindDataToObject(static_cast<BindingData *>(this), static_cast<BindingData *>(&impl_->data_->radian_), [=]() {}, updateWidget);
    impl_->eventHolder_ += bindDataToObject(static_cast<BindingData *>(this), static_cast<BindingData *>(&impl_->data_->xRadius_), [=]() {}, updateWidget);
    impl_->eventHolder_ += bindDataToObject(static_cast<BindingData *>(this), static_cast<BindingData *>(&impl_->data_->yRadius_), [=]() {}, updateWidget);
    impl_->eventHolder_ += bindDataToObject(static_cast<BindingData *>(this), static_cast<BindingData *>(&impl_->data_->color_), [=]() {}, updateWidget);
    impl_->eventHolder_ += bindDataToObject(static_cast<BindingData *>(this), static_cast<BindingData *>(&impl_->data_->text_), [=]() {}, updateWidget);
    //impl_->eventHolder_ += bindDataToObject(static_cast<BindingData *>(this), static_cast<BindingData *>(&impl_->data_->boundVars_), [=]() {}, updateWidget);
}


UiRoiEllipse::~UiRoiEllipse() {
    impl_->eventHolder_.clear();
}


bool UiRoiEllipse::isOnObject(const QPointF &pos, Qt::CursorShape &mouseDirection) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || layerManager->isLayerToolDisabled(this))
        return false;

    const auto &data = impl_->data_;
    if (data->hasEmptyAttitudes())
        return false;

    QPointF pos2 = qRotatedCoordinate(cv2qt(data->center_), pos, -data->radian_);
    float radian = 0;

    // 是否初始移动
    if (impl_->movingStartPoint_) {
        mouseDirection = Qt::CrossCursor;
    }
    // 判断是否落在圆周区域(先判断圆周避免缩放到很小没法再放大)
    else if (impl_->isOnBorder(pos2, &radian)) {
        mouseDirection = radianToDirection(radian + data->radian_);
    }
    // 判断是否落在旋转热点区域
    else if (impl_->isOnHotSpot_rotate(pos2)) {
        mouseDirection = Qt::OpenHandCursor;
    }
    // 判断是否落在中心热点区域
    else if (impl_->isOnHotSpot_center(pos2)) {
        mouseDirection = Qt::SizeAllCursor;
    }
    else if (impl_->isOnHotSpot_text(pos2)) {
        mouseDirection = Qt::IBeamCursor;
    }
    else {
        mouseDirection = Qt::ArrowCursor;
        return false;
    }
    return true;
}

void UiRoiEllipse::paint(QPainter &qp, bool isDrawHotSpot) {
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


bool UiRoiEllipse::Impl::isOnHotSpot_text(const QPointF &pos) const {

    if (!this->textRect_)
        return false;

    const auto &data = this->data_;
    // 注意 textRect_ 相对于窗口的旋转后的坐标

    // 相对于窗口摆正后的坐标
    QPointF textPos = qRotatedCoordinate(QPointF(0, 0), this->textRect_->topLeft(), data->radian_);
    // 相对于原图摆正后的坐标
    textPos = thiz_->widgetToImage(textPos);

    // 相对于roi摆正后的坐标
    textPos = qRotatedCoordinate(cv2qt(data->center_), textPos, -data->radian_);

    //QPointF pos2 = qRotatedCoordinate(cv2qt(data->center_), pos, data->radian_);
    QRectF rextRect = { textPos, thiz_->widgetToImage(this->textRect_->size()) };

    LOG_DEBUG("textRect_ = {}, {}", rextRect, pos);
    LOG_DEBUG("rextRect.isOnObject(pos) = {}", rextRect.contains(pos));

    if (rextRect.contains(pos))
        return true;

    return false;
}

bool UiRoiEllipse::Impl::isOnHotSpot_rotate(const QPointF &pos) const {
    const auto &data = this->data_;
    double rx = data->xRadius_;
    double ry = data->yRadius_;

    // 计算切线为-45度角时的x,y值
    double x = rx * rx / sqrt(rx * rx + ry * ry);
    double y = ry * ry / sqrt(rx * rx + ry * ry);

    QPointF rotatePoint = { data->center_->x + x + thiz_->widgetToImage(ROI_HOTSPOT_DISTANCE),
                            data->center_->y - y - thiz_->widgetToImage(ROI_HOTSPOT_DISTANCE) };
    qreal r = thiz_->widgetToImage(ROI_HOTSPOT_RADIUS + ROI_MASK_MARGIN);
    if (qDistance2(pos, rotatePoint) <= r * r)
        return true;
    else
        return false;
}

bool UiRoiEllipse::Impl::isOnHotSpot_center(const QPointF &pos) const {
    const auto &data = this->data_;
    qreal r = thiz_->widgetToImage(ROI_HOTSPOT_RADIUS + ROI_MASK_MARGIN);
    if (qDistance2(pos, cv2qt(data->center_)) <= r * r)
        return true;
    else
        return false;
}

bool UiRoiEllipse::Impl::isOnBorder(const QPointF &pos, float *radian) const {
    const auto &data = this->data_;
    //  落入大圆不落入小圆内
    double halfBorder = thiz_->widgetToImage(ROI_MASK_MARGIN + ROI_LINE_WIDTH/2);
    bool inBigEllipse = qPointInEllipse(pos, cv2qt(data->center_), data->xRadius_ + halfBorder, data->yRadius_ + halfBorder);
    bool inSmallEllipse = qPointInEllipse(pos, cv2qt(data->center_), std::max(data->xRadius_ - halfBorder, 0.), std::max(data->yRadius_ - halfBorder, 0.));
    bool matched = (inBigEllipse && !inSmallEllipse);

    if (matched && radian != nullptr) {
        // 计算角度
        *radian = atan2(pos.y() - data->center_->y, pos.x() - data->center_->x);
    }

    return matched;
}

void UiRoiEllipse::Impl::showPosition() {
    std::string text = fmt::format("center={:.3f}, radius={:.3f},{:.3f}, angle={:.3f}",
        data_->center_,
        data_->xRadius_,
        data_->yRadius_,
        radianToAngle(data_->radian_));

    thiz_->showStatusMessage(QString::fromStdString(text), 3000);
}

// ============================================================
// runInitialize: 状态初始化
// 原流程: grabMouse(Cross) -> 清空半径 -> movingStartPoint 标记 ->
//         WaitForCenter(圆心跟随鼠标)-> 左键落点 -> DraggingRadius(对角拖拽定半径)->
//         释放/按下/双击任一提交 -> finishInit 进入编辑; 非左键取消 -> cancelInit
// ============================================================
void UiRoiEllipse::runInitialize() {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return;

    impl_->data_->xRadius_ = 0;
    impl_->data_->yRadius_ = 0;
    impl_->data_->center_ = cv::Point2f(0, 0);
    impl_->movingStartPoint_ = std::make_shared<QPointF>(cv2qt(impl_->data_->center_));

    m_state = EllipseState::WaitForCorner;
    run_mode_ = RunMode::Init;

    layerManager->setFocusedLayerTool(this);
    this->widget()->grabMouse(Qt::CrossCursor);
    this->update();
}

// ============================================================
// handleInitEvents: 初始化阶段事件处理(switch(m_state) 分发)
// ============================================================
bool UiRoiEllipse::handleInitEvents(QEvent *event) {
    switch (m_state) {

        // ---- 第一阶段: 等待左键落第一点, 圆心/鼠标跟随预览 ----
        case EllipseState::WaitForCorner: {
            const auto onMoving = [this](QEvent *event) {
                PTD;
                const QPointF &pos = widgetToImage(getMousePos(event));
                auto onScopeExit = this->data_->scopedTriggerSource(Widget::kFromConfigRois);
                impl_->data_->center_ = qt2cv(pos);
                this->update();

                // 设定移动中的顶点
                this->widget()->setCursor(Qt::CrossCursor);
                return true;
            };
            if (event->type() == QEvent::HoverMove || event->type() == QEvent::MouseMove) {
                return onMoving(event);
            }

            const auto waitMouseButtonPress = [this](QEvent *event) {
                PTD;
                const auto *mouseEvent = dynamic_cast<QMouseEvent *>(event);
                if (!mouseEvent) return true;

                // 检测鼠标位置落在控件之内
                QPoint pos = getMousePos(event);
                bool isOnWidget = this->widget()->rect().contains(pos);
                if(!isOnWidget) return false;

                if (mouseEvent->buttons().testFlag(Qt::LeftButton)) {
                    // 左键落点: 进入对角拖拽阶段
                    auto onScopeExit = this->data_->scopedTriggerSource(Widget::kFromConfigRois);
                    impl_->movingStartPoint_ = std::make_shared<QPointF>(widgetToImage(mouseEvent->pos()));
                    impl_->data_->isInitialized_ = true;
                    impl_->data_->center_ = qt2cv(*impl_->movingStartPoint_);
                    impl_->data_->xRadius_ = (0);
                    impl_->data_->yRadius_ = (0);
                    this->widget()->setCursor(Qt::SizeFDiagCursor);
                    impl_->showPosition();
                    this->update();
                    m_state = EllipseState::DraggingCorner;
                } else {
                    // 非左键 / 在控件外: 取消
                    cancelInit();
                }
                return true;
            };
            if (event->type() == QEvent::MouseButtonPress) {
                return waitMouseButtonPress(event);
            }

            return false;
        }

        // ---- 第二阶段: 对角拖拽确定长/短轴, 释放/按下/双击任一提交 ----
        case EllipseState::DraggingCorner: {
            const auto onMoving = [this](QEvent *event) {
                const QPointF &pos = widgetToImage(getMousePos(event));

                // 设定移动中的顶点
                auto onScopeExit = this->data_->scopedTriggerSource(Widget::kFromConfigRois);
                impl_->data_->center_ = qt2cv((pos + *impl_->movingStartPoint_) / 2);
                impl_->data_->xRadius_ = (::abs(pos.x() - impl_->data_->center_->x) * ::sqrt(2.0));
                impl_->data_->yRadius_ = (::abs(pos.y() - impl_->data_->center_->y) * ::sqrt(2.0));

                Qt::CursorShape cursorShape = radianToDirection(::atan2(pos.y() - impl_->data_->center_->y, pos.x() - impl_->data_->center_->x));
                this->widget()->setCursor(cursorShape);
                impl_->showPosition();
                this->update();
                return true;
            };
            if (event->type() == QEvent::HoverMove || event->type() == QEvent::MouseMove) {
                return onMoving(event);
            }

            const auto onClicked = [=](QEvent *event) {
                const auto *mouseEvent = dynamic_cast<QMouseEvent *>(event);
                if (!mouseEvent) return false;
                const QPointF &pos = widgetToImage(mouseEvent->pos());

                auto onScopeExit = this->data_->scopedTriggerSource(Widget::kFromConfigRois);
                impl_->data_->center_ = qt2cv((pos + *impl_->movingStartPoint_) / 2);
                impl_->data_->xRadius_ = (::abs(pos.x() - impl_->data_->center_->x) * ::sqrt(2.0));
                impl_->data_->yRadius_ = (::abs(pos.y() - impl_->data_->center_->y) * ::sqrt(2.0));
                if (impl_->data_->xRadius_ == 0 && impl_->data_->yRadius_ == 0) {
                    impl_->data_->xRadius_ = (ROI_DEFAULT_MIN_SIZE / 2.0);
                    impl_->data_->yRadius_ = (ROI_DEFAULT_MIN_SIZE / 3.0);
                }
                impl_->movingStartPoint_.reset();

                impl_->showPosition();
                this->update();
                finishInit();
                return true;
            };
            if (event->type() == QEvent::MouseButtonPress ||
                event->type() == QEvent::MouseButtonRelease ||
                event->type() == QEvent::MouseButtonDblClick) {
                return onClicked(event);
            }
            return false;
        }

        default: {
            return false;
        }
    }
}

// ============================================================
// finishInit: 创建成功兜底(释放/按下/双击任一提交)
// 对应原始 releaseMouse -> clearInitialingTask -> trigger kInit ->
//         runWorkaroundMaskCursor -> runEdit 流程
// ============================================================
void UiRoiEllipse::finishInit() {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    this->widget()->releaseMouse();
    this->widget()->setCursor(Qt::ArrowCursor);
    layerManager->setFocusedLayerTool(nullptr);
    layerManager->clearInitialingTask();

    impl_->movingStartPoint_.reset();
    this->triggerEvent(BindingData::kInit);
    runWorkaroundMaskCursor(Qt::ArrowCursor);
    runEdit();
}

// ============================================================
// cancelInit: 创建失败兜底(非左键取消)
// 对应原始 runInitialize 末尾 finally 的 remove 分支
// ============================================================
void UiRoiEllipse::cancelInit() {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    this->widget()->releaseMouse();
    this->widget()->setCursor(Qt::ArrowCursor);

    layerManager->setFocusedLayerTool(nullptr);
    layerManager->clearInitialingTask();
    layerManager->remove(this);

    impl_->movingStartPoint_.reset();
    run_mode_ = RunMode::Idle;
    m_state = EllipseState::Idle;
}

// ============================================================
// runEdit: 进入可编辑主循环
// 原流程: 非只读非引用时进入 doWhile 主循环; 悬停更新光标; 左键命中分派到 runRotate/runMove/runResize;
//         右键命中弹出 runContextMenu; 只读/引用时返回空 Promise(即不响应交互)
// ============================================================
void UiRoiEllipse::runEdit() {
    run_mode_ = RunMode::Edit;
    m_state = EllipseState::Idle;
    this->widget()->setCursor(Qt::ArrowCursor);
    this->update();
}

// ============================================================
// handleEditEvents: 编辑阶段事件处理(switch(m_state) 分发)
// Idle: 悬停更新光标, 左键/右键命中分派到对应子状态
// DraggingMove / DraggingRotate / DraggingResize: 转给对应 handleXxx
// ============================================================
bool UiRoiEllipse::handleEditEvents(QEvent *event) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (data_->isRef_ || this->isReadonly_) return false;

    switch (m_state) {
        // ---- 空闲态: 悬停更新光标 / 点击分派 ----
        case EllipseState::Idle: {
            // 鼠标移动, 根据位置设置鼠标形状
            const auto onMoving = [this](QEvent *event) {
                const QPointF &pos = widgetToImage(getMousePos(event));

                // 判断是否落在圆周区域(先判断圆周避免缩放到很小没法再放大)
                Qt::CursorShape mouseDirection = Qt::ArrowCursor;
                if (isOnObject(pos, mouseDirection)) {
                    this->widget()->setCursor(mouseDirection);
                }
                return false;   // 允许其他 ROI 也感知悬停
            };
            if (event->type() == QEvent::HoverMove || event->type() == QEvent::MouseMove) {
                return onMoving(event);
            }

            if (event->type()  != QEvent::MouseButtonPress) return false;

            // 鼠标点击, 根据位置判断进入其他状态
            const auto waitMouseButtonPress = [this, layerManager](QEvent *event) {
                if (getData()->hasEmptyAttitudes())
                    return false; // 空姿态就不要操作了

                const auto *mouseEvent = dynamic_cast<QMouseEvent *>(event);
                if (!mouseEvent) return false; // will goto doWhile

                // 获取姿态调整后的位置
                const std::shared_ptr<RoiEllipse> &data = impl_->data_;
                const QPointF &pos = qRotatedCoordinate(cv2qt(data->center_), widgetToImage(mouseEvent->pos()), -data->radian_);

                // 判断是否落在圆周区域(先判断圆周避免缩放到很小没法再放大)
                float radian = 0;
                if (impl_->isOnBorder(pos, &radian)) {
                    if (mouseEvent->buttons().testFlag(Qt::RightButton)) {
                        runContextMenu(mouseEvent->pos(), {});
                        return true;
                    }
                    else if (mouseEvent->buttons().testFlag(Qt::LeftButton)) {
                        auto mouseDirection = radianToDirection(radian + data->radian_);
                        runResize(mouseDirection);
                        return true;
                    }
                }
                // 判断是否落在热点区域
                else if (impl_->isOnHotSpot_rotate(pos)) {
                    layerManager->setFocusedLayerTool(this);
                    runRotate();
                    return true;
                }
                // 判断是否落在中心热点区域
                else if (impl_->isOnHotSpot_center(pos)) {
                    if (mouseEvent->buttons().testFlag(Qt::RightButton)) {
                        runContextMenu(mouseEvent->pos(), {});
                        return true;
                    }
                    else if (mouseEvent->buttons().testFlag(Qt::LeftButton)) {
                        layerManager->setFocusedLayerTool(this);
                        runMove();
                        return true;
                    }
                }
                // 判断是否落在文字上
                else if (impl_->isOnHotSpot_text(pos)) {
                    if (mouseEvent->buttons().testFlag(Qt::RightButton)) {
                        runContextMenu(mouseEvent->pos(), {});
                        return true;
                    }
                    else if (mouseEvent->buttons().testFlag(Qt::LeftButton)) {
                        layerManager->setFocusedLayerTool(this);
                        runModifyText(mouseEvent->pos());
                        return true;
                    }
                }

                this->widget()->setCursor(Qt::ArrowCursor);
                return false;
            };
            return waitMouseButtonPress(event);
        }

        case EllipseState::DraggingMove: {
            return handleMoveEvent(event);
        }
        case EllipseState::DraggingRotate: {
            return handleRotateEvent(event);
        }
        case EllipseState::DraggingResize: {
            return handleResizeEvent(event);
        }

        default: {
            return false;
        }
    }
}

void UiRoiEllipse::runRotate() {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return;

    m_state = EllipseState::DraggingRotate;
    impl_->initialRadian_ = impl_->data_->radian_;
    this->widget()->grabMouse(Qt::ClosedHandCursor);
}

// ============================================================
// handleRotate: 旋转事件处理
// 原始公式: radian = atan2(pos - center) + atan2(y, x)
// (x,y 是旋转柄相对中心的偏移: x=rx²/√(rx²+ry²), y=ry²/√(rx²+ry²))
// ============================================================
bool UiRoiEllipse::handleRotateEvent(QEvent *event) {
    // 旋转状态
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return false;

    // 鼠标移动, 旋转本组件
    const auto waitMouseMove = [this, layerManager](QEvent *event) {
        const auto *mouseEvent = dynamic_cast<QMouseEvent *>(event);
        if (!mouseEvent) return false;

        const QPointF &pos = widgetToImage(mouseEvent->pos());
        LOG_DEBUG("mouse = {}", mouseEvent->pos());

        auto onScopeExit = this->data_->scopedTriggerSource(Widget::kFromConfigRois);

        // 获取姿态调整后的位置
        //const std::shared_ptr<Attitude> &attitude = impl_->data_->getAttitude0();
        const std::shared_ptr<RoiEllipse> &data = impl_->data_;

        // 计算切线为-45度角时的x,y值(旋转柄所在位置)
        double rx = data->xRadius_;
        double ry = data->yRadius_;
        double x = rx * rx / sqrt(rx * rx + ry * ry);
        double y = ry * ry / sqrt(rx * rx + ry * ry);

        data->radian_ = (::atan2(pos.y() - data->center_->y, pos.x() - data->center_->x)
                      + ::atan2(y, x));

        // 转换为不含姿态调整的位置
        //data->imageToAttitude(data, attitude.get());
        //QPointF pos = qRotatedCoordinate(data->center_, mouseEvent->pos(), -data->radian_);

        layerManager->notifyMove(this);
        impl_->showPosition();
        this->update();
        return true;
    };
    if (event->type() == QEvent::MouseMove) {
        return waitMouseMove(event);
    }

    if (event->type() == QEvent::MouseButtonRelease) {
        this->widget()->releaseMouse();
        layerManager->notifyMove(this);
        layerManager->setFocusedLayerTool(nullptr);
        m_state = EllipseState::Idle;
        return true;
    }

    return false;
}

void UiRoiEllipse::runMove() {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return;

    m_state = EllipseState::DraggingMove;
    impl_->initialCenter_ = impl_->data_->center_;
    this->widget()->grabMouse(Qt::SizeAllCursor);
}

// ============================================================
// handleMove: 移动事件处理
// 原始实现: center 直接跟随鼠标(简单实现, center = qt2cv(pos))
// ============================================================
bool UiRoiEllipse::handleMoveEvent(QEvent *event) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return false;

    // 鼠标移动, 移动本组件
    const auto waitMouseMove = [this, layerManager](QEvent *event) {
        const auto *mouseEvent = dynamic_cast<QMouseEvent *>(event);
        if (!mouseEvent) return false;

        auto onScopeExit = this->data_->scopedTriggerSource(Widget::kFromConfigRois);

        const QPointF &pos = widgetToImage(mouseEvent->pos());
        // 获取姿态调整后的位置
        //const std::shared_ptr<Attitude> &attitude = impl_->data_->getAttitude0();
        const std::shared_ptr<RoiEllipse> &data = impl_->data_;
        data->center_ = qt2cv(pos);
        // 转换为不含姿态调整的位置
        //data->imageToAttitude(data, attitude.get());

        layerManager->notifyMove(this);
        impl_->showPosition();
        this->update();
        return true;
    };
    if (event->type() == QEvent::MouseMove) {
        return waitMouseMove(event);
    }

    // 鼠标松开
    if (event->type() == QEvent::MouseButtonRelease) {
        this->widget()->releaseMouse();
        layerManager->notifyMove(this);
        layerManager->setFocusedLayerTool(nullptr);
        m_state = EllipseState::Idle;
        return true;
    }

    return false;
}

void UiRoiEllipse::runResize(const Qt::CursorShape &mouseDirection) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return;

    m_state = EllipseState::DraggingResize;
    impl_->initialXRadius_ = impl_->data_->xRadius_;
    impl_->initialYRadius_ = impl_->data_->yRadius_;
    impl_->initialCenter_  = impl_->data_->center_;
    impl_->mouseDirection_ = mouseDirection;

    layerManager->setFocusedLayerTool(this);
    this->widget()->grabMouse(mouseDirection);
}

// ============================================================
// handleResize: 尺寸拉伸事件处理
// 原始逻辑:
//   swapHV = radianToDirection(radian_) != SizeHorCursor(光标水平方向与椭圆水平方向不一致时交换)
//   SizeHorCursor: 仅拉伸 x 轴, y 保持在椭圆上(通过 sy = 1 - (dy/yr)² 反推 xr = dx/√sy)
//   SizeVerCursor: 仅拉伸 y 轴, x 保持在椭圆上
//   其他(对角线方向): 原始代码 default 分支留空(同比例拉伸由用户直观控制, 但源码没实现, 原样保留)
// ============================================================
bool UiRoiEllipse::handleResizeEvent(QEvent *event) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return false;

    // 鼠标移动, 拉伸
    const auto waitMouseMove = [this, layerManager](QEvent *event) {
        const auto *mouseEvent = dynamic_cast<QMouseEvent *>(event);
        if (!mouseEvent) return false;

        auto onScopeExit = this->data_->scopedTriggerSource(Widget::kFromConfigRois);

        // 获取姿态调整后的位置
        //const std::shared_ptr<Attitude> &attitude = impl_->data_->getAttitude0();
        const std::shared_ptr<RoiEllipse> &data = impl_->data_;
        // 拉伸时中心点不动, 简单器件, 采用相对于中心点的坐标判断
        QPointF pos = qRotatedCoordinate(cv2qt(data->center_), widgetToImage(mouseEvent->pos()), -data->radian_);

        // 因为传入的direction为鼠标显示的方向, 跟实际椭圆的方向不一致
        // 通过判断椭圆的旋转方向, 决定是否交换拉伸的方向
        bool swapHV = (radianToDirection(data->radian_) != Qt::SizeHorCursor);
        Qt::CursorShape operation = impl_->mouseDirection_;
        if (swapHV) {
            if (operation == Qt::SizeHorCursor) operation = Qt::SizeVerCursor;
            else if (operation == Qt::SizeVerCursor) operation = Qt::SizeHorCursor;
        }

        LOG_DEBUG("swapHV = {}, operation = {}\n", swapHV, (int)operation);

        // 保障鼠标尽量在椭圆的圆周上
        double dx = ::abs(pos.x() - data->center_->x);
        double dy = ::abs(pos.y() - data->center_->y);
        switch (operation) {
            case Qt::SizeHorCursor: { // ↔
                // 仅拉伸横坐标
                double sy = 1 - (dy / data->yRadius_) * (dy / data->yRadius_);
                data->xRadius_ = ((sy <= 0 ? dx : dx / sqrt(sy)));
                break;
            }
            case Qt::SizeVerCursor: { // ↕
                // 仅拉伸纵坐标
                double sx = 1 - (dx / data->xRadius_) * (dx / data->xRadius_);
                data->yRadius_ = ((sx <= 0 ? dy : dy / sqrt(sx)));
                break;
            }
            default:
                // 同比例拉伸横纵坐标
                break;
        }

        // 转换为不含姿态调整的位置
        //data->imageToAttitude(data, attitude.get());
        impl_->data_->xRadius_ = data->xRadius_;
        impl_->data_->yRadius_ = data->yRadius_;

        layerManager->notifyMove(this);
        impl_->showPosition();
        this->update();
        return true;
    };
    if (event->type() == QEvent::MouseMove) {
        return waitMouseMove(event);
    }

    // 鼠标松开
    if (event->type() == QEvent::MouseButtonRelease) {
        this->widget()->releaseMouse();
        layerManager->notifyMove(this);
        layerManager->setFocusedLayerTool(nullptr);
        m_state = EllipseState::Idle;
        return true;
    }

    return false;
}

// 右键菜单
void UiRoiEllipse::runContextMenu(const QPointF &mousePos, const std::function<void(QMenu *, const FnAddMenu &)> &onMenuCreated) {
    UiRoi::runContextMenu(mousePos, onMenuCreated);
}