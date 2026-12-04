#include "ui/roi/roi_rectangle.h"
#include "ui/layer_manager.h"
#include "types/attitude.h"
#include "utils/log.h"
#include "utils/qt_utils.h"
#include "utils/cv_utils.h"
#include "utils/format.h"
#include "utils/event_holder.h"

#include <QPainter>
#include <QKeyEvent>
#include <QStyleOption>
#include <QMainWindow>


AP_REGISTRATION{
    anypro::registration::class_<RoiRectangle>()
        .base<Roi>()
        .property("radian", &RoiRectangle::radian_)
        .property("center", &RoiRectangle::center_)
        .property("radian", &RoiRectangle::size_)
        .property("useScanLine", &RoiRectangle::useScanLine_);
}

class UiRoiRectangle::Impl {
public:
    Impl(UiRoiRectangle *thiz) : thiz_(thiz) { }

    UiRoiRectangle                     *thiz_;
    std::shared_ptr<RoiRectangle>       data_;                      // 数据对象
    bool                                isStraightenRect_{false};   // 是否为正交矩形
    std::shared_ptr<QPointF>            movingStartPoint_;          // 初始移动起点
    std::shared_ptr<QRectF>             textRect_;                  // 文本显示的位置
    EventHolder                         eventHolder_;               // 数据绑定句柄

    // runResize 固化参数
    Qt::CursorShape                     resizeDirection_{Qt::ArrowCursor};
    Qt::WindowFrameSection              resizeEdge_{Qt::NoSection}; //
    double                              initLeft_{0.};              //
    double                              initRight_{0.};             //
    double                              initTop_{0.};               //
    double                              initBottom_{0.};            //

    bool isOnHotSpot_rotate(const QPointF &pos) const;     // 落入旋转柄上
    bool isOnHotSpot_text(const QPointF &pos) const;       // 落入标签文字上
    bool isOnHotSpot_center(const QPointF &pos) const;     // 落入区域中心点
    bool isOnBorder(const QPointF &pos,
                    Qt::WindowFrameSection *edge,
                    Qt::CursorShape *mouseDirection) const;// 落入区域边框

    void showPosition();
};

// 矩形边的位置转成鼠标图标呈现的角度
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

// 根据角度旋转后的鼠标箭头方向
static Qt::CursorShape getRotatedMouseDirection(double radian, const Qt::CursorShape &mouseDirection) {
    Qt::CursorShape ret = mouseDirection;
    bool swapHV = (radianToDirection(radian) != Qt::SizeHorCursor);
    if (swapHV) {
        if (ret == Qt::SizeFDiagCursor) ret = Qt::SizeBDiagCursor;
        else if (ret == Qt::SizeBDiagCursor) ret = Qt::SizeFDiagCursor;
        else if (ret == Qt::SizeHorCursor) ret = Qt::SizeVerCursor;
        else if (ret == Qt::SizeVerCursor) ret = Qt::SizeHorCursor;
    }
    return ret;
}

static void roiInitTable(RoiRectangle *roi) {
    roi->cfgTable_->push_back({ "center", &roi->center_ });
    roi->cfgTable_->push_back({ "radian", &roi->radian_ });
    roi->cfgTable_->push_back({ "size",   &roi->size_ });
    roi->cfgTable_->push_back({ "useScanLine", &roi->useScanLine_ });
}

RoiRectangle::RoiRectangle(const std::string &roiType)
    : Roi(roiType, Roi::kImageArea) {
    if (roiType != "straight_rectangle"
        && roiType != "rectangle")
        throw std::runtime_error("roiType not supported");

    roiInitTable(this);
    // 默认大小和位置
    this->radian_ = (0);
    this->center_ = cv::Point2f(0, 0);
    this->size_ = cv::Size2f(ROI_DEFAULT_VISIABLE_RECT.width(),
        ROI_DEFAULT_VISIABLE_RECT.height());
    this->useScanLine_ = false;

    color_ = QColor();
}

RoiRectangle::RoiRectangle(const RoiRectangle &right)
    : Roi(right) {
    roiInitTable(this);
    this->center_ = right.center_;
    this->radian_ = right.radian_;
    this->size_ = right.size_;
    this->useScanLine_ = right.useScanLine_;
}

cv::RotatedRect RoiRectangle::minAreaRect() const {
    return cv::RotatedRect(this->center_, size_, radianToAngle(radian_));
}

// 获取roi区域的图像(超出图像范围的部分, 使用patchBgra填充)
std::pair<cv::Mat, cv::RotatedRect> RoiRectangle::roiImage(const cv::Mat &inputImage, const cv::Scalar &patchBgra, bool tryInPlace, bool isMarginTransparent) const {
    return Roi::roiImage(inputImage, patchBgra, tryInPlace, isMarginTransparent);
}

// 获取姿态
Attitude RoiRectangle::getAttitude() const {
    Attitude ret;
    ret.score_ = 0;
    ret.radian_ = this->radian_;
    ret.center_ = this->center_;
    return ret;
}

// 获取中心
cv::Point2f RoiRectangle::getCenter() const {
    return this->center_;
}

// 判断点是否在Roi区域之内
bool RoiRectangle::contains(const cv::Point2f &point) const {
    const cv::Point2f &pos = cvRotatedCoordinate(center_, point, -radian_);
    cv::Rect2f rect{
        center_->x - size_->width / 2,
        center_->y - size_->height / 2,
        size_->width,
        size_->height
    };
    return rect.contains(pos);
}

// 从绑定的姿态位置的区域(从this Roi对象), 转成相对于图像的区域
std::shared_ptr<Roi> RoiRectangle::attitudeToImage(const Attitude *attitude) const {
    if (attitude == nullptr) {
        // 变量不存在
        return std::dynamic_pointer_cast<Roi>(const_cast<RoiRectangle *>(this)->shared_from_this());
    }
    else {
        std::shared_ptr<RoiRectangle> ret = std::make_shared<RoiRectangle>(*this);
        ret->detachAttitude(attitude);
        return ret;
    }
}

// 从相对于图像的区域, 转到绑定的姿态位置的区域
std::shared_ptr<Roi> RoiRectangle::imageToAttitude(const Attitude *attitude) const {
    if (attitude == nullptr) {
        // 变量不存在
        return std::dynamic_pointer_cast<Roi>(const_cast<RoiRectangle *>(this)->shared_from_this());
    }
    else {
        std::shared_ptr<RoiRectangle> ret = std::make_shared<RoiRectangle>(*this);
        ret->attachAttitude(attitude);
        return ret;
    }
}

// 解绑姿态变量(从相对于姿态的坐标, 转成图像坐标)
void RoiRectangle::detachAttitude(const Attitude *attitude) {
    if (!attitude) return;
    this->center_ = cvAddAttitude(this->center_, *attitude);
    this->radian_ = this->radian_ + attitude->radian_;
}

// 绑定姿态变量(从图像坐标, 转成相对于姿态的坐标)
void RoiRectangle::attachAttitude(const Attitude *attitude) {
    if (!attitude) return;
    this->center_ = cvRemoveAttitude(this->center_, *attitude);
    this->radian_ = this->radian_ - attitude->radian_;
}

void RoiRectangle::paint(UiRoi &uiRoi, QPainter &qp, bool isFirstInGroup, bool isDrawHotSpot) {
    QSizeF widgetSize = qp.clipBoundingRect().size();
    LOG_DEBUG("uiRoi paint rc = {}\n", widgetSize);

    QPointF center = uiRoi.imageToWidget(cv2qt(center_));
    double width = uiRoi.imageToWidget(size_->width);
    double height = uiRoi.imageToWidget(size_->height);
    if (!qIsFinite(center)
        || !qIsNormal(width)
        || !qIsNormal(height))
        return;

    LOG_DEBUG("center = {}, size = {}, radian = {}", center_, size_, radian_);
    qp.save();
    qp.setRenderHints(QPainter::Antialiasing);
    qp.rotate(radian_ * 180 / M_PI);

    center = qRotatedCoordinate(QPointF(0, 0), center, -radian_);

    const QColor &color = uiRoi.allocateColor(color_);

    // 画矩形
    qreal lineWidth = ROI_LINE_WIDTH;
    QPen pen;
    uiRoi.setPenStyle(&pen, color, lineWidth);
    pen.setCapStyle(Qt::PenCapStyle::RoundCap);
    pen.setJoinStyle(Qt::PenJoinStyle::RoundJoin);
    qp.setPen(pen);
    QRectF rect = { center.x() - width / 2, center.y() - height / 2, width, height };
    qp.drawRect(rect);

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
    qp.drawLine(rect.x(), center.y(),
        rect.x() + rect.width(), center.y());

    QPen pen3;
    uiRoi.setPenStyle(&pen3, color1, ROI_LINE_WIDTH_THINE); //粗线
    pen3.setStyle(Qt::PenStyle::DotLine);
    pen3.setCapStyle(Qt::PenCapStyle::RoundCap);
    pen3.setJoinStyle(Qt::PenJoinStyle::RoundJoin);
    qp.setPen(pen3);
    qp.drawLine(center.x(), rect.y(),
        center.x(), rect.y() + rect.height());

    // 画箭头方向
    uiRoi.drawArrow(qp,
        QPointF{ rect.x() + rect.width() - ROI_ARROW_LEN, center.y() },
        QPointF{ rect.x() + rect.width(), center.y() },
        color1);

    // 画扫描线
    QColor color2;
    lightness = color.lightnessF();
    lightness = lightness + (1 - lightness) * 0.1;
    color2.setHslF(color.hslHueF(), color.hslSaturationF(), lightness, color.alphaF());
    if (this->useScanLine_) {
#define SCAN_LINE_INTERVAL 15.0
#define SCAN_LINE_LENGTH 25.0
        int count = (int)(width / SCAN_LINE_INTERVAL + 0.5);
        if (count <= 0) count = 1;

        double scanLineLength = std::min(SCAN_LINE_LENGTH, rect.height());
        double y0 = center.y() - scanLineLength / 2;
        double y1 = center.y() + scanLineLength / 2;


        if (count % 2 == 0) {
            // 偶数
            for (int i = 0; i < count / 2; ++i) {
                double x0 = center.x() - i * SCAN_LINE_INTERVAL - (SCAN_LINE_INTERVAL / 2.0);
                uiRoi.drawArrow(qp, { x0, y0 }, { x0, y1 }, color2);
                double x1 = center.x() + i * SCAN_LINE_INTERVAL + (SCAN_LINE_INTERVAL / 2.0);
                uiRoi.drawArrow(qp, { x1, y0 }, { x1, y1 }, color2);
            }
        }
        else {
            // 奇数
            double x = center.x();
            uiRoi.drawArrow(qp, { x, y0 }, { x, y1 }, color2);
            for (int i = 0; i < count / 2; ++i) {
                double x0 = center.x() - i * SCAN_LINE_INTERVAL;
                uiRoi.drawArrow(qp, { x0, y0 }, { x0, y1 }, color2);
                double x1 = center.x() + i * SCAN_LINE_INTERVAL;
                uiRoi.drawArrow(qp, { x1, y0 }, { x1, y1 }, color2);
            }
        }
    }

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

        QPointF rotateCenter = { center.x() + width / 2,
                                 center.y() - height / 2 };

        if(!static_cast<UiRoiRectangle &>(uiRoi).impl_->isStraightenRect_)
            uiRoi.drawRotateHandler(qp, rotateCenter, color2);
    }

    // 画标签文字
    if (!this->text_->empty()) {
        //QBrush brush4(color);
        //brush4.setStyle(Qt::BrushStyle::SolidPattern);
        QPen penText(color);
        //penText.setStyle(Qt::PenStyle::SolidLine);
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
            font.setBold(false);
            font.setWeight(QFont::ExtraLight);
            qp.setFont(font);
            const QFontMetrics &fm = qp.fontMetrics();
            textRect = fm.boundingRect(text);
            if (textRect.width() + 18 < width
                && textRect.height() + 4 < height) {
                minFontSize = testFontSize;
            }
            else {
                maxFontSize = testFontSize;
            }
        }
        LOG_DEBUG("textRect = {}", textRect);

        QPointF point = { center.x() - width / 2 + ROI_LABEL_MARGIN + lineWidth, center.y() - height / 2 };
        QSize textSize = { textRect.width() + 8, textRect.height() };
        textRect = QRect{ point.toPoint(), textSize };
        // 位置保存到roi对象
        UiRoiRectangle *roiRectangle = dynamic_cast<UiRoiRectangle *>(&uiRoi);
        if (roiRectangle != nullptr && isFirstInGroup) {
            if (roiRectangle->impl_->textRect_)
                *roiRectangle->impl_->textRect_ = textRect;
            else
                roiRectangle->impl_->textRect_ = std::make_shared<QRectF>(textRect);
        }

        LOG_DEBUG("textRect = {}", textRect);
        //qp.drawRect(textRect);
        uiRoi.drawHollowFont(qp, font, text, textRect, color);
        //qp.setClipRect(textRect, Qt::ClipOperation::IntersectClip);
    }

    qp.restore();
}

bool RoiRectangle::equals(const Roi& other) const {
    RoiRectangle* otherRectangle = dynamic_cast<RoiRectangle*>(const_cast<Roi*>(&other));
    if (otherRectangle == nullptr) {
        return false;
    }
    return this->radian_ == otherRectangle->radian_
        && this->center_ == otherRectangle->center_
        && this->size_ == otherRectangle->size_;
}

static std::shared_ptr<Roi> insureRoi(const std::string &roiType, const std::shared_ptr<Roi> &roi) {
    if (roi) {
        if (roiType != roi->roiType_)
            throw std::invalid_argument(fmt::format("roiType not match  = {}, {}", roiType, roi->roiType_));
        return roi;
    }

    auto data = std::make_shared<RoiRectangle>(roiType);
    return data;
}

UiRoiRectangle::UiRoiRectangle(const std::string &roiType, const std::shared_ptr<Roi> &roi)
    : UiRoi(roiType, insureRoi(roiType, roi))
    , impl_(new Impl(this)) {
    //TlApplication::assertGuiThread();
    PTD;
    LOG_DEBUG("new UiRoiRectangle = {}", this);

    auto updateWidget = [=](BindingData::EventType eventType, const boost::any &eventValue, const boost::any &src) {
        if (eventType == BindingData::kEdit) {
            impl_->data_->triggerEvent(eventType, eventValue, (src.empty() ? impl_->data_->triggerSource() : src));
        }
        this->update();
    };

    impl_->isStraightenRect_ = (roiType == "straight_rectangle");
    impl_->data_ = std::dynamic_pointer_cast<RoiRectangle>(data_);

    impl_->eventHolder_ += bindDataToObject(static_cast<BindingData *>(this), static_cast<BindingData *>(&impl_->data_->center_), [=]() {}, updateWidget);
    impl_->eventHolder_ += bindDataToObject(static_cast<BindingData *>(this), static_cast<BindingData *>(&impl_->data_->radian_), [=]() {}, updateWidget);
    impl_->eventHolder_ += bindDataToObject(static_cast<BindingData *>(this), static_cast<BindingData *>(&impl_->data_->size_), [=]() {}, updateWidget);
    impl_->eventHolder_ += bindDataToObject(static_cast<BindingData *>(this), static_cast<BindingData *>(&impl_->data_->useScanLine_), [=]() {}, updateWidget);
    impl_->eventHolder_ += bindDataToObject(static_cast<BindingData *>(this), static_cast<BindingData *>(&impl_->data_->color_), [=]() {}, updateWidget);
    impl_->eventHolder_ += bindDataToObject(static_cast<BindingData *>(this), static_cast<BindingData *>(&impl_->data_->text_), [=]() {}, updateWidget);
    //impl_->eventHolder_ += bindDataToObject(static_cast<BindingData *>(this), static_cast<BindingData *>(&impl_->data_->boundVars_), [=]() {}, updateWidget);
}


UiRoiRectangle::~UiRoiRectangle() {
    LOG_DEBUG("delete UiRoiRectangle = {}", this);
    PTD;
    impl_->eventHolder_.clear();
}


bool UiRoiRectangle::isOnObject(const QPointF &pos, Qt::CursorShape &mouseDirection) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || layerManager->isLayerToolDisabled(this)) {
        LOG_INFO("===> isOnObject, first false");
        return false;
    }

    const auto &data = impl_->data_;
    if (data->hasEmptyAttitudes()) {
        LOG_INFO("===> isOnObject, hasEmptyAttitudes false");
        return false;
    }

    QPointF pos2 = qRotatedCoordinate(cv2qt(data->center_), pos, -data->radian_);
    Qt::WindowFrameSection edge = Qt::NoSection;

    // 是否初始移动
    if (impl_->movingStartPoint_) {
        LOG_INFO("===> isOnObject, movingStartPoint_");
        mouseDirection = Qt::CrossCursor;
    }
    // 判断是否落在圆周区域(先判断圆周避免缩放到很小没法再放大)
    else if (impl_->isOnBorder(pos2, &edge, &mouseDirection)) {
        // 抓住鼠标`
        mouseDirection = getRotatedMouseDirection(data->radian_, mouseDirection);
    }
    // 判断是否落在热点区域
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
        LOG_INFO("===> isOnObject, default Qt::ArrowCursor");
        return false;
    }
    return true;
}

void UiRoiRectangle::paint(QPainter &qp, bool isDrawHotSpot) {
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

bool UiRoiRectangle::Impl::isOnHotSpot_rotate(const QPointF &pos) const {
    if (this->isStraightenRect_)
        return false;

    const auto &data = this->data_;
    QPointF rotatePoint = { data->center_->x + data->size_->width / 2 + thiz_->widgetToImage(ROI_HOTSPOT_DISTANCE),
                            data->center_->y - data->size_->height / 2 - thiz_->widgetToImage(ROI_HOTSPOT_DISTANCE) };
    qreal r = thiz_->widgetToImage(ROI_HOTSPOT_RADIUS + ROI_MASK_MARGIN);
    if (qDistance2(pos, rotatePoint) <= r * r)
        return true;
    else
        return false;
}


bool UiRoiRectangle::Impl::isOnHotSpot_text(const QPointF &pos) const {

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


bool UiRoiRectangle::Impl::isOnHotSpot_center(const QPointF &pos) const {
    const auto &data = this->data_;
    qreal r = thiz_->widgetToImage(ROI_HOTSPOT_RADIUS + ROI_MASK_MARGIN);
    if (qDistance2(pos, cv2qt(data->center_)) <= r * r)
        return true;
    else
        return false;
}

bool UiRoiRectangle::Impl::isOnBorder(const QPointF &pos, Qt::WindowFrameSection *edge, Qt::CursorShape *mouseDirection) const {
    //  落入大框不落入小框内
    const auto &data = this->data_;
    double halfBorder = thiz_->widgetToImage(ROI_MASK_MARGIN + ROI_LINE_WIDTH/2);
    QRectF bigRect = { data->center_->x - data->size_->width / 2 - halfBorder,
                       data->center_->y - data->size_->height / 2 - halfBorder,
                       data->size_->width + halfBorder * 2,
                       data->size_->height + halfBorder * 2 };
    QRectF smallRect = { data->center_->x - data->size_->width / 2 + halfBorder,
                         data->center_->y - data->size_->height / 2 + halfBorder,
                         std::max(data->size_->width - halfBorder * 2, 0.),
                         std::max(data->size_->height - halfBorder * 2, 0.) };

    bool inBigRect = bigRect.contains(pos);
    bool inSmallRect = smallRect.contains(pos);
    bool matched = (inBigRect && !inSmallRect);
    LOG_INFO("===> pos: {}, bigRect: {}, smallRect: {}, bigRect.contains: {}, smallRect.contains: {}", pos, bigRect, smallRect, inBigRect, inSmallRect);

    if (matched && edge != nullptr && mouseDirection != nullptr) {
        // 计算鼠标所在何处边沿
        double r2 = (halfBorder) * (halfBorder); // 角度热点区域的半径的平方
        if (qDistance2(pos, QPointF(data->center_->x - data->size_->width / 2, data->center_->y - data->size_->height / 2)) <= r2) {
            *edge = Qt::TopLeftSection;
            *mouseDirection = Qt::SizeFDiagCursor;
        }
        else if (qDistance2(pos, QPointF(data->center_->x + data->size_->width / 2, data->center_->y - data->size_->height / 2)) <= r2) {
            *edge = Qt::TopRightSection;
            *mouseDirection = Qt::SizeBDiagCursor;
        }
        else if (qDistance2(pos, QPointF(data->center_->x - data->size_->width / 2, data->center_->y + data->size_->height / 2)) <= r2) {
            *edge = Qt::BottomLeftSection;
            *mouseDirection = Qt::SizeBDiagCursor;
        }
        else if (qDistance2(pos, QPointF(data->center_->x + data->size_->width / 2, data->center_->y + data->size_->height / 2)) <= r2) {
            *edge = Qt::BottomRightSection;
            *mouseDirection = Qt::SizeFDiagCursor;
        }
        else if (bigRect.left() <= pos.x() && smallRect.left() >= pos.x()) {
            *edge = Qt::LeftSection;
            *mouseDirection = Qt::SizeHorCursor;
        }
        else if (bigRect.right() >= pos.x() && smallRect.right() <= pos.x()) {
            *edge = Qt::RightSection;
            *mouseDirection = Qt::SizeHorCursor;
        }
        else if (bigRect.top() <= pos.y() && smallRect.top() >= pos.y()) {
            *edge = Qt::TopSection;
            *mouseDirection = Qt::SizeVerCursor;
        }
        else if (bigRect.bottom() >= pos.y() && smallRect.bottom() <= pos.y()) {
            *edge = Qt::BottomSection;
            *mouseDirection = Qt::SizeVerCursor;
        }
        else {
            *edge = Qt::NoSection;
            *mouseDirection = Qt::ArrowCursor;
        }
    }

    return matched;
}

void UiRoiRectangle::Impl::showPosition() {
    std::string text;
    if (::abs(::fmod(data_->radian_, 360.0)) < 1e-2) {
        cv::Point2f pos = data_->center_ - cv::Point2f(data_->size_ / 2.0f);
        text = fmt::format("pos={:.3f}, size={:.3f}", pos, data_->size_);
    }
    else {
        text = fmt::format("center={:.3f}, size={:.3f}, angle={:3f}", data_->center_, data_->size_, radianToAngle(data_->radian_));
    }

    thiz_->showStatusMessage(QString::fromStdString(text), 3000);
}

// ==================================================
// 接口1: 新建矩形ROI初始化流程(对应原Promise版本runInitialize)
// 流程: 点击确定第一个对角点 → 拖拽拉第二个对角点 → 释放完成进入编辑
// ==================================================
void UiRoiRectangle::runInitialize() {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return;

    // 全局捕获鼠标, 设置十字光标
    this->widget()->grabMouse(Qt::CrossCursor);

    impl_->data_->size_ = cv::Size2f(0, 0);
    impl_->data_->center_ = cv::Point2f(0, 0);
    impl_->movingStartPoint_ = std::make_shared<QPointF>(cv2qt(impl_->data_->center_));

    // 注册全局聚焦和初始化任务锁, 支持上层强制取消
    layerManager->setFocusedLayerTool(this);
    layerManager->setInitializingTask(this);

    // 安装事件过滤器, 接管当前Widget的所有鼠标/键盘事件
    //this->widget()->installEventFilter(this);
    // 不安装事件过滤器: 事件由 LayerManager 统一分发进来

    // 进入第一阶段: 等待用户左键点击确定中心点
    // 切换顶层模式为创建模式, eventFilter自动路由到handleInitEvents
    run_mode_ = RunMode::Init;
    m_state = RectangleState::WaitForCorner;
    LOG_INFO("===> runInitialize: {}", impl_->data_->text_);
}

bool UiRoiRectangle::handleInitEvents(QEvent *event) {
    const std::shared_ptr<LayerManager> layerManager = this->layerManager_.lock();
    if (!layerManager || !this->widget()) return false;

    // 鼠标移动, 根据位置设置鼠标形状
    auto onMoving = [=](QEvent *event) {
        PTD;
        QPointF pos = widgetToImage(getMousePos(event));
        auto onScopeExit = impl_->data_->scopedTriggerSource(Widget::kFromConfigRois);
        impl_->data_->center_ = qt2cv(pos);
        this->update();

        // 设定移动中的顶点
        this->widget()->setCursor(Qt::CrossCursor);
    };

    switch (m_state) {
        // ==============================================
        // 第一阶段: 等待左键点击确定中心点(对应原第一层doWhile循环)
        // ==============================================
        case RectangleState::WaitForCorner: {
            // 2. 处理鼠标移动: 实时更新中心点预览
            if (event->type() == QEvent::HoverMove || event->type() == QEvent::MouseMove) {
                onMoving(event);
                return true; // 拦截事件, 不再向下传递
            }

            // 3. 处理鼠标按下: 判定左键/非左键分支(完全照搬原waitMouseButtonPress逻辑)
            if (event->type() == QEvent::MouseButtonPress) {
                PTD;
                const QMouseEvent *mouseEvent = dynamic_cast<QMouseEvent *>(event);
                if (!mouseEvent) return false;

                if (mouseEvent->buttons().testFlag(Qt::LeftButton)) {
                    // 左键合法点击: 进入拖拽阶段
                    QPoint pos = getMousePos(event);
                    bool isOnWidget = this->widget()->rect().contains(pos);
                    if (!isOnWidget) return true; // 点击越界, 继续等待

                    // 记录中心点, 切换到拖拽状态(完全照搬原点击后逻辑)
                    impl_->movingStartPoint_ = std::make_shared<QPointF>(widgetToImage(mouseEvent->pos()));
                    auto onScopeExit = impl_->data_->scopedTriggerSource(Widget::kFromConfigRois);
                    impl_->data_->isInitialized_ = true;
                    impl_->data_->center_ = qt2cv(*impl_->movingStartPoint_);
                    impl_->data_->size_ = {0, 0};
                    this->widget()->setCursor(Qt::SizeFDiagCursor);
                    impl_->showPosition();
                    this->update();

                    // 设定鼠标独占状态
                    layerManager->setFocusedLayerTool(this);
                    m_state = RectangleState::DraggingCorner;
                    return true;
                } else {
                    // 非左键点击: 取消创建(完全照搬原throw分支)
                    cancelInit();
                    return true;
                }
            }
            return false; // 其他事件放行
        }

        // ==============================================
        // 第二阶段: 拖拽拉取矩形大小(对应原第二层doWhile循环)
        // ==============================================
        case RectangleState::DraggingCorner: {
            // 1. 处理鼠标移动: 实时更新矩形尺寸和光标(完全照搬原onMoving逻辑)
            if (event->type() == QEvent::HoverMove || event->type() == QEvent::MouseMove) {
                QPointF pos = this->widgetToImage(getMousePos(event));
                auto onScopeExit = impl_->data_->scopedTriggerSource(Widget::kFromConfigRois);

                // 以中心点为基准计算宽高, 和原逻辑完全一致
                const QPointF &start = *impl_->movingStartPoint_;
                impl_->data_->center_ = qt2cv((pos + start) / 2);
                impl_->data_->size_ = cv::Size2f(std::abs(pos.x() - start.x()), std::abs(pos.y() - start.y()));

                // 根据鼠标所在象限切换斜向光标(完全照搬原光标判断逻辑)
                if ((pos.x() < start.x() && pos.y() < start.y()) || (pos.x() >= start.x() && pos.y() >= start.y())) {
                    this->widget()->setCursor(Qt::SizeFDiagCursor); // ⤡
                } else {
                    this->widget()->setCursor(Qt::SizeBDiagCursor); // ⤡
                }

                impl_->showPosition();
                this->update();
                return true;
            }

            // 3. 处理确认事件: 鼠标释放/再次点击/双击都可确认(完全照搬原onClicked逻辑)
            if (event->type() == QEvent::MouseButtonPress ||
                event->type() == QEvent::MouseButtonRelease ||
                event->type() == QEvent::MouseButtonDblClick) {
                const QMouseEvent *mouseEvent = static_cast<QMouseEvent *>(event);
                // 仅响应左键释放确认, 避免右键误触
                // 实际只能是鼠标释放, 拖拽状态下鼠标始终是按下的, 因此这里只能释放.
                if (mouseEvent->buttons().testFlag(Qt::LeftButton) || event->type() == QEvent::MouseButtonRelease) {
                    QPointF pos = this->widgetToImage(mouseEvent->pos());
                    auto onScopeExit = impl_->data_->scopedTriggerSource(Widget::kFromConfigRois);

                    // 最终计算矩形尺寸
                    const QPointF &start = *impl_->movingStartPoint_;
                    impl_->data_->center_ = qt2cv((pos + start) / 2);
                    impl_->data_->size_ = cv::Size2f(std::abs(pos.x() - start.x()), std::abs(pos.y() - start.y()));
                    // 兜底逻辑: 拖拽距离为0时赋予默认最小尺寸, 避免生成无效ROI(完全照搬原逻辑)
                    if (impl_->data_->size_->width <= 0 && impl_->data_->size_->height <= 0) {
                        impl_->data_->size_ = cv::Size2f(static_cast<float>(ROI_DEFAULT_MIN_SIZE), ROI_DEFAULT_MIN_SIZE * 2 / 3.0);
                    }

                    impl_->movingStartPoint_.reset();
                    impl_->showPosition();
                    this->update();

                    // 确认完成初始化
                    finishInit(true);
                    return true;
                }
            }
            return false;
        }

        default: {
            return false;
        }
    }
}

// ==============================================
// 初始化流程收尾: 对应原finally和成功后链式调用逻辑
// ==============================================
void UiRoiRectangle::finishInit(bool success) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return;

    // 取消事件独占状态
    // 【原始逻辑对齐】公共兜底清理: 无论成功/失败都必须执行(对应原finally块)
    this->widget()->releaseMouse();
    this->widget()->setCursor(Qt::ArrowCursor);
    layerManager->setFocusedLayerTool(nullptr);
    layerManager->clearInitialingTask();
    // 移除事件过滤器, 结束初始化阶段的事件接管
    //this->widget()->removeEventFilter(this);

    // 创建失败: 移除临时ROI对象(对应原异常分支清理)
    if (!success) {
        layerManager->remove(this);
        return;
    }

    // 【原始逻辑对齐】创建成功后续流程
    // 触发初始化完成事件, 通知所有观察者
    this->triggerEvent(BindingData::kInit);
    // 执行Qt光标补丁, 解决光标状态不同步问题
    runWorkaroundMaskCursor(Qt::ArrowCursor);
    // 自动进入常驻编辑状态, 和原链式调用runEdit完全一致
    runEdit();
}

void UiRoiRectangle::cancelInit() {
    finishInit(false);
}

void UiRoiRectangle::runEdit() {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return;

    // 进入常驻编辑状态, 安装事件过滤器接管当前Widget所有事件
    // this->widget()->removeEventFilter(this);
    // this->widget()->installEventFilter(this);
    // 不安装事件过滤器: 事件由 LayerManager 统一分发进来

    // 切换顶层模式为编辑模式, eventFilter自动路由到handleEditEvents
    this->widget()->setCursor(Qt::ArrowCursor);
    run_mode_ = RunMode::Edit;
    m_state = RectangleState::Idle;

    LOG_INFO("===> runEdit: {}", impl_->data_->text_);
}

bool UiRoiRectangle::handleEditEvents(QEvent *event) {
    if (data_->isRef_ || this->isReadonly_) return false;
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return false;

    switch (m_state) {
        case RectangleState::Idle: {
            // ==============================================
            // 编辑空闲状态: 完全对齐原始runEdit的悬停处理+命中路由逻辑
            // ==============================================
            // 鼠标悬停/移动: 复用原始isOnObject命中测试逻辑, 动态切换光标
            if (event->type() == QEvent::HoverMove || event->type() == QEvent::MouseMove) {
                const QPointF pos = this->widgetToImage(getMousePos(event));
                // 判断是否落在周边区域(先判断周边避免缩放到很小没法再放大)
                Qt::CursorShape mouseDirection = Qt::ArrowCursor;
                if (isOnObject(pos, mouseDirection)) {
                    LOG_INFO("===> handleEditEvents MouseMove: {}, {}, onObject: {}", impl_->data_->text_, pos, mouseDirection);
                    this->widget()->setCursor(mouseDirection);
                } else {
                    this->widget()->setCursor(Qt::ArrowCursor);
                    LOG_INFO("===> handleEditEvents MouseMove: {}, {}, not onObject: {}", impl_->data_->text_, pos, mouseDirection);
                }
                return true;
            }

            // 鼠标点击, 根据位置判断进入其他状态
            // 鼠标按下: 执行命中测试, 命中对应区域后调用对应run函数, 和原始逻辑完全一致
            if (event->type() == QEvent::MouseButtonPress) {
                PTD;
                if (getData()->hasEmptyAttitudes()) {
                    return false;   // 空姿态就不要操作了
                }

                const QMouseEvent *mouseEvent = dynamic_cast<QMouseEvent*>(event);
                if (!mouseEvent) return true;

                // 获取姿态调整后的位置
                const auto &data = impl_->data_;
                // 旋转逆变换: 将鼠标坐标转换为ROI摆正后的局部坐标系, 和原始命中测试前置逻辑完全一致
                QPointF pos = qRotatedCoordinate(cv2qt(data->center_), widgetToImage(mouseEvent->pos()), -data->radian_);

                // 判断是否落在边的区域(先判断圆周避免缩放到很小没法再放大)
                Qt::WindowFrameSection edge = Qt::NoSection;
                Qt::CursorShape mouseDirection = Qt::ArrowCursor;
                if (impl_->isOnBorder(pos, &edge, &mouseDirection)) {
                    LOG_INFO("===> handleEditEvents MouseButtonPress: {}, onBorder: {}", impl_->data_->text_, mouseDirection);
                    if (mouseEvent->buttons().testFlag(Qt::RightButton)) {
                        runContextMenu(mouseEvent->pos(), {});
                        return true;
                    }
                    if (mouseEvent->buttons().testFlag(Qt::LeftButton)) {
                        runResize(edge, mouseDirection);
                        return true;
                    }
                }
                // 判断是否落在旋转热点区域
                else if (impl_->isOnHotSpot_rotate(pos)) {
                    LOG_INFO("===> handleEditEvents MouseButtonPress: {}, onHotSpot rotate: {}", impl_->data_->text_, mouseDirection);
                    runRotate();
                    return true;
                }
                // 判断是否落在中心热点区域
                else if (impl_->isOnHotSpot_center(pos)) {
                    LOG_INFO("===> handleEditEvents MouseButtonPress: {}, onHotSpot center: {}", impl_->data_->text_, mouseDirection);
                    if (mouseEvent->buttons().testFlag(Qt::RightButton)) {
                        runContextMenu(mouseEvent->pos(), {});
                        return true;
                    }
                    if (mouseEvent->buttons().testFlag(Qt::LeftButton)) {
                        runMove();
                        return true;
                    }
                }
                // 判断是否落在文字上
                else if (impl_->isOnHotSpot_text(pos)) {
                    LOG_INFO("===> handleEditEvents MouseButtonPress: {}, onHotSpot text: {}", impl_->data_->text_, mouseDirection);
                    if (mouseEvent->buttons().testFlag(Qt::RightButton)) {
                        runContextMenu(mouseEvent->pos(), {});
                        return true;
                    }
                    if (mouseEvent->buttons().testFlag(Qt::LeftButton)) {
                        layerManager->setFocusedLayerTool(this);
                        runModifyText(mouseEvent->pos());
                        this->widget()->releaseMouse();
                        layerManager->setFocusedLayerTool(nullptr);
                        return true;
                    }
                }
                // 点击在空白区域恢复默认光标
                LOG_INFO("===> handleEditEvents MouseButtonPress: {}, not onHotSpot: {}", impl_->data_->text_, mouseDirection);
                this->widget()->setCursor(Qt::ArrowCursor);
                return true;
            }
            return false;
        }
        case RectangleState::DraggingMove: {
            return handleMoveEvents(event);
        }
        case RectangleState::DraggingRotate: {
            return handleRotateEvents(event);
        }
        case RectangleState::DraggingResize: {
            return handleResizeEvents(event);
        }
        default: {
            return false;
        }
    }
}

void UiRoiRectangle::runRotate() {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return;

    m_state = RectangleState::DraggingRotate;

    layerManager->setFocusedLayerTool(this);
    this->widget()->grabMouse(Qt::ClosedHandCursor);
}

// ==================================================
// 函数内部完整处理: 点击进入→鼠标移动更新→释放收尾全流程
// ==================================================
bool UiRoiRectangle::handleRotateEvents(QEvent *event) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return false;

    // 2. 鼠标移动: 对应原始waitMouseMove回调的弧度计算逻辑
    if (event->type() == QEvent::MouseMove) {
        const QMouseEvent *mouseEvent = dynamic_cast<QMouseEvent *>(event);
        if (!mouseEvent) return false;

        const QPointF pos = this->widgetToImage(mouseEvent->pos());
        LOG_DEBUG("mouse = {}", mouseEvent->pos());

        auto onScopeExit = impl_->data_->scopedTriggerSource(Widget::kFromConfigRois);

        // 原始逻辑: 鼠标点相对中心极角 + 宽高比偏移 = 当前旋转弧度
        const std::shared_ptr<RoiRectangle> &data = impl_->data_;
        data->radian_ = ::atan2(pos.y() - data->center_->y, pos.x() - data->center_->x)
                      + ::atan2(data->size_->height, data->size_->width);

        layerManager->notifyMove(this);
        impl_->showPosition();
        this->update();

        return true;
    }

    // 3. 鼠标释放: 对应原始waitMouseButtonRelease + finally块清理逻辑
    if (event->type() == QEvent::MouseButtonRelease) {
        this->triggerEvent(BindingData::kCustomEvent, "__rotate__");
        this->widget()->releaseMouse();
        layerManager->notifyMove(this);

        layerManager->setFocusedLayerTool(nullptr);
        m_state = RectangleState::Idle;
        return true;
    }
    return false;
}

void UiRoiRectangle::runMove() {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return;

    m_state = RectangleState::DraggingMove;

    layerManager->setFocusedLayerTool(this);
    this->widget()->grabMouse(Qt::SizeAllCursor);
}

// ==================================================
// 函数内部完整处理: 点击进入→鼠标移动更新→释放收尾全流程
// ==================================================
bool UiRoiRectangle::handleMoveEvents(QEvent *event) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return false;

    // 鼠标移动, 移动本组件
    if (event->type() == QEvent::MouseMove) {
        PTD;
        const QMouseEvent *mouseEvent = dynamic_cast<QMouseEvent*>(event);
        if (!mouseEvent) return true;

        const QPointF &pos = this->widgetToImage(mouseEvent->pos());

        auto onScopeExit = impl_->data_->scopedTriggerSource(Widget::kFromConfigRois);

        const std::shared_ptr<RoiRectangle> &data = impl_->data_;
        data->center_ = qt2cv(pos); // 原始逻辑: 中心点直接跟随鼠标

        layerManager->notifyMove(this);
        impl_->showPosition();
        this->update();

        return true;
    }

    // 3. 鼠标释放: 对应原始waitMouseButtonRelease + finally块清理逻辑
    if (event->type() == QEvent::MouseButtonRelease) {
        this->triggerEvent(BindingData::kCustomEvent, "__move__");
        this->widget()->releaseMouse();
        layerManager->notifyMove(this);

        layerManager->setFocusedLayerTool(nullptr);
        m_state = RectangleState::Idle;
        return true;
    }
    return false;
}

void UiRoiRectangle::runResize(Qt::WindowFrameSection edge, const Qt::CursorShape &mouseDirection) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return;

    // 获取姿态调整后的位置
    const std::shared_ptr<RoiRectangle> &data = impl_->data_;
    const auto center = qRotatedCoordinate(QPointF(0, 0), cv2qt(data->center_), -data->radian_);
    impl_->initLeft_   = (center.x() - data->size_->width / 2);
    impl_->initRight_  = (center.x() + data->size_->width / 2);
    impl_->initTop_    = (center.y() - data->size_->height / 2);
    impl_->initBottom_ = (center.y() + data->size_->height / 2);

    impl_->resizeEdge_ = edge;
    impl_->resizeDirection_ = mouseDirection;
    m_state = RectangleState::DraggingResize;

    layerManager->setFocusedLayerTool(this);
    this->widget()->grabMouse(impl_->resizeDirection_);
}

// ==================================================
// 函数内部完整处理: 点击进入→鼠标移动更新→释放收尾全流程
// ==================================================
bool UiRoiRectangle::handleResizeEvents(QEvent *event) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return false;

    // 获取姿态调整后的位置
    const std::shared_ptr<RoiRectangle> &data = impl_->data_;
    double  &left   = impl_->initLeft_;
    double  &right  = impl_->initRight_;
    double  &top    = impl_->initTop_;
    double  &bottom = impl_->initBottom_;

    // 2. 鼠标移动: 对应原始waitMouseMove回调的边缘缩放计算逻辑
    if (event->type() == QEvent::MouseMove) {
        PTD;
        const QMouseEvent *mouseEvent = dynamic_cast<QMouseEvent *>(event);
        if (!mouseEvent) return false;

        QPointF pos = qRotatedCoordinate(QPointF(0, 0), widgetToImage(mouseEvent->pos()), -data->radian_);

        // 完全复用原始各边缘锚点的尺寸计算逻辑, 无任何修改
        switch (impl_->resizeEdge_) {
            case Qt::LeftSection: {
                // 仅改变左边
                left = pos.x();
                break;
            }
            case Qt::TopSection: {
                // 仅改变上边
                top = pos.y();
                break;
            }
            case Qt::RightSection: {
                // 仅改变右边
                right = pos.x();
                break;
            }
            case Qt::BottomSection: {
                // 仅改变下边
                bottom = pos.y();
                break;
            }
            case Qt::TopLeftSection: {
                // 改变左上边
                left = pos.x();
                top = pos.y();
                break;
            }
            case Qt::TopRightSection: {
                // 改变右上边
                right = pos.x();
                top = pos.y();
                break;
            }
            case Qt::BottomLeftSection: {
                // 改变左下边
                left = pos.x();
                bottom = pos.y();
                break;
            }
            case Qt::BottomRightSection: {
                // 改变右下边
                right = pos.x();
                bottom = pos.y();
                break;
            }
            default: {
                break;
            }
        }

        auto onScopeExit = impl_->data_->scopedTriggerSource(Widget::kFromConfigRois);

        data->size_ = cv::Size2f(::abs(right - left), ::abs(bottom - top));
        QPointF center = QPointF((left + right) / 2, (top + bottom) / 2);
        data->center_ = qt2cv(qRotatedCoordinate(QPointF(0, 0), center, data->radian_));

        layerManager->notifyMove(this);
        impl_->showPosition();
        this->update();

        return true;
    }

    // 3. 鼠标释放: 对应原始waitMouseButtonRelease + finally块清理逻辑, 保留最小尺寸兜底
    if (event->type() == QEvent::MouseButtonRelease) {
        if (data->size_->width <= 0 && data->size_->height <= 0) {
            data->size_ = cv::Size2f(static_cast<float>(ROI_DEFAULT_MIN_SIZE), ROI_DEFAULT_MIN_SIZE * 2 / 3.0);
        }
        this->triggerEvent(BindingData::kResize);
        this->widget()->releaseMouse();
        layerManager->notifyMove(this);

        impl_->resizeEdge_ = Qt::NoSection;
        layerManager->setFocusedLayerTool(nullptr);
        m_state = RectangleState::Idle;
        return true;
    }

    return false;
}

// 右键菜单
void UiRoiRectangle::runContextMenu(const QPointF &mousePos, const std::function<void(QMenu *, const FnAddMenu &)> &onMenuCreated) {
    UiRoi::runContextMenu(mousePos, [=](QMenu *menu, const FnAddMenu &addMenu) {

        QAction *actionScanLine = menu->addAction(
            QIcon(QPixmap(":/icons/scan_line.png")),
            tr("Show scan lines"));
        actionScanLine->setObjectName("actionScanLine");
        actionScanLine->setCheckable(true);
        actionScanLine->setChecked(impl_->data_->useScanLine_);
        addMenu(actionScanLine, [=] {
            return promise::newPromise(PM_LOC, [=](promise::Defer defer) {
                auto onScopeExit = impl_->data_->scopedTriggerSource(Widget::kFromConfigRois);
                impl_->data_->useScanLine_ = !impl_->data_->useScanLine_;
                defer.resolve(PM_LOC);
            });
        });

        // 允许继承者定制菜单
        if (onMenuCreated)
            onMenuCreated(menu, addMenu);
    });
}