#include "ui/roi/roi_freedraw.h"
#include "ui/layer_manager.h"
#include "types/attitude.h"
#include "utils/log.h"
#include "utils/qt_utils.h"
#include "utils/cv_utils.h"
#include "utils/event_holder.h"

#include <QPainter>
#include <QKeyEvent>
#include <QStyleOption>
#include <QMenu>


AP_REGISTRATION{
    anypro::registration::class_<RoiFreeDraw>()
        .base<Roi>()
        .property_readonly("points", &RoiFreeDraw::points_);
}

class UiRoiFreeDraw::Impl {
public:
    Impl(UiRoiFreeDraw *thiz) : thiz_(thiz) {}

    UiRoiFreeDraw                  *thiz_;
    std::shared_ptr<RoiFreeDraw>    data_;                      // 数据对象
    std::shared_ptr<QPointF>        movingPoint_;               // 初始移动中(尚未确定的顶点)
    std::shared_ptr<QRectF>         textRect_;                  // 文本显示的位置
    EventHolder                     eventHolder_;               // 数据绑定句柄
    bool                            isPolyline_{false};         // 是否为闭合范围

    int                             moveType_{0};               // 0-整体移动所有点 / 1-以质心旋转所有点

    // 拖拽 / 初始化缓存(runXxx 进入时写, handleXxx 使用)
    QPointF                         dragStartImagePos_;         // 鼠标按下图像坐标
    VList<cv::Point2f>              oldPoints_;                 // runMove 起始点快照
    cv::Point2f                     oldCorner_;                 // runResize 起始角点快照
    size_t                          cornerIndex_{0};            // runResize 当前顶点下标

    // 双击判定(AddingPoints 阶段)
    using Clock = std::chrono::steady_clock::time_point;
    std::shared_ptr<std::shared_ptr<Clock>> singleClickTime_;
    std::shared_ptr<std::shared_ptr<Clock>> doubleClickTime_;
    bool                            hasSingleClickTime_{false};
    bool                            hasDoubleClickTime_{false};

    bool isOnHotSpot_text(const QPointF &pos) const;            // 落入标签文字上
    bool isOnCorner(const QPointF &pos, size_t *cornerIndex) const;
    bool isOnBorder(const QPointF &pos, size_t *startIndex, size_t *endIndex) const;
    void showPosition();
    void setPoint(size_t offset, const QPointF &point, bool isTriggerEvent);

    double calculateAngle(const cv::Point2f& line1Start, const cv::Point2f& line1End, const cv::Point2f& line2Start, const cv::Point2f& line2End);

    // 旋转多边形
    std::vector<cv::Point2f> rotatePolygon(const std::vector<cv::Point2f>& polygon, const cv::Point2f& center, float angleDeg);
    void rotatePolygon(const std::vector<cv::Point2f>& polygon, const cv::Point2f& center, float angleDeg, std::vector<QPointF> &dstpolygon);
};

static void roiInitTable(RoiFreeDraw *roi) {
    roi->cfgTable_->push_back({ "points", &roi->points_ });
}

RoiFreeDraw::RoiFreeDraw(const std::string &roiType)
    : Roi(roiType, Roi::kImageArea) {

    if (roiType != "polygon" && roiType != "polyline")
        throw std::runtime_error("roiType not supported");

    roiInitTable(this);
}

RoiFreeDraw::RoiFreeDraw(const RoiFreeDraw &right)
    : Roi(right) {
    roiInitTable(this);
    this->points_ = right.points_;
}

cv::RotatedRect RoiFreeDraw::minAreaRect() const {
    std::vector<cv::Point2f> points{ points_.begin(), points_.end() };
    if (points.empty())
        return {};
    cv::RotatedRect rotateRect = cv::minAreaRect(points);
    return rotateRect;
}

// 获取roi区域的图像(超出图像范围的部分, 使用patchBgra填充)
std::pair<cv::Mat, cv::RotatedRect> RoiFreeDraw::roiImage(const cv::Mat &inputImage, const cv::Scalar &patchBgra, bool tryInPlace, bool isMarginTransparent) const {
    std::vector<cv::Point2f> points{ points_.begin(), points_.end() };

    float xmin = points[0].x;
    float xmax = points[0].x;
    float ymin = points[0].y;
    float ymax = points[0].y;

    for (size_t i = 0; i < points.size(); ++i) {
        const auto &point = points[i];
        xmin = std::min(point.x, xmin);
        xmax = std::max(point.x, xmax);
        ymin = std::min(point.y, ymin);
        ymax = std::max(point.y, ymax);
    }

    cv::Rect2f rect(cv::Point2f(xmin, ymin), cv::Point2f(xmax, ymax));
    cv::RotatedRect rotatedRect = { (rect.tl() + rect.br()) / 2.0f, rect.size(), 0 };

    if (points.size() < 3) return { cv::Mat(), rotatedRect };

    cv::Point2f tl = rect.tl();
    for (auto &point : points) {
        point -= tl;
    }

    cv::Mat cropped = cvGetCroppedImage(
        inputImage,
        rect,
        true,
        patchBgra,
        (tryInPlace || isMarginTransparent) // 补充边界透明时, 一定可以先在原图上构建而不影响原图
    );

    if (cropped.empty() || !isMarginTransparent)
        return { cv::Mat(), rotatedRect };

    if (cropped.channels() == 1) {
        cv::cvtColor(cropped, cropped, cv::COLOR_GRAY2BGRA);
    }
    else if (cropped.channels() == 3) {
        cv::cvtColor(cropped, cropped, cv::COLOR_BGR2BGRA);
    }

    cv::Mat transparentImage(cropped.size(), CV_8UC4, cv::Scalar(0, 0, 0, 0));

    // 在透明图像上绘制圆
    cv::Scalar color(255, 255, 255, 255); // 填充颜色, 白色
    std::vector<cv::Point> ipoints{ points.begin(), points.end() };
    cv::fillPoly(transparentImage, ipoints, color);

    // 将原始图像与透明图像进行按位与操作, 获取圆区域内的图像
    cv::Mat bitWised;
    cv::bitwise_and(cropped, transparentImage, bitWised);

    // 将圆区域内的图像与透明图像进行混合, 将圆区域外的部分用透明色填充
    //cv::Mat resultImage;
    //cv::addWeighted(bitWised, 1.0, transparentImage, 0.0, 0, resultImage);

    return { bitWised, rotatedRect };
}

// 获取姿态
Attitude RoiFreeDraw::getAttitude() const {
    Attitude ret;
    ret.score_ = 0;
    ret.radian_ = 0;
    return ret;
}

// 获取中心
cv::Point2f RoiFreeDraw::getCenter() const {
    if (points_.empty()) return cv::Point2f(0, 0);

    float minX = points_[0].x;
    float maxX = points_[0].x;
    float minY = points_[0].y;
    float maxY = points_[0].y;

    for (const auto& p : points_) {
        minX = std::min(minX, p.x);
        maxX = std::max(maxX, p.x);
        minY = std::min(minY, p.y);
        maxY = std::max(maxY, p.y);
    }

    return cv::Point2f((minX + maxX) / 2.0f, (minY + maxY) / 2.0f);
}

// 判断点是否在Roi区域之内
bool RoiFreeDraw::contains(const cv::Point2f &point) const {
    //LOG_INFO("points_.size = {}", points_.size());
    std::vector<cv::Point2f> points{ points_.begin(), points_.end() };
    double result = cv::pointPolygonTest(points, point, false);
    return (result >= 0);
}

// 从绑定的姿态位置的区域(从this Roi对象), 转成相对于图像的区域
std::shared_ptr<Roi> RoiFreeDraw::attitudeToImage(const Attitude *attitude) const {
    if (attitude == nullptr) {
        // 变量不存在
        return std::dynamic_pointer_cast<Roi>(const_cast<RoiFreeDraw *>(this)->shared_from_this());
    }
    else {
        std::shared_ptr<RoiFreeDraw> ret = std::make_shared<RoiFreeDraw>(*this);
        ret->detachAttitude(attitude);
        return ret;
    }
}

// 从相对于图像的区域, 转到绑定的姿态位置的区域
std::shared_ptr<Roi> RoiFreeDraw::imageToAttitude(const Attitude *attitude) const {
    if (attitude == nullptr) {
        // 变量不存在
        return std::dynamic_pointer_cast<Roi>(const_cast<RoiFreeDraw *>(this)->shared_from_this());
    }
    else {
        std::shared_ptr<RoiFreeDraw> ret = std::make_shared<RoiFreeDraw>(*this);
        ret->attachAttitude(attitude);
        return ret;
    }
}

// 解绑姿态变量(从相对于姿态的坐标, 转成图像坐标)
void RoiFreeDraw::detachAttitude(const Attitude *attitude) {
    if (!attitude) return;
    // 计算各个点旋转后的坐标
    for (cv::Point2f &point : this->points_) {
        point = cvAddAttitude(point, *attitude);
    }
}

// 绑定姿态变量(从图像坐标, 转成相对于姿态的坐标)
void RoiFreeDraw::attachAttitude(const Attitude *attitude) {
    if (!attitude) return;
    // 计算各个点旋转后的坐标
    for (cv::Point2f &point : this->points_) {
        point = cvRemoveAttitude(point, *attitude);
    }
}

void RoiFreeDraw::paint(UiRoi &uiRoi, QPainter &qp, bool isFirstInGroup, bool isDrawHotSpot) {
    this->paint(uiRoi, qp, isFirstInGroup, isDrawHotSpot, nullptr);
}

void RoiFreeDraw::paint(UiRoi &uiRoi, QPainter &qp, bool isFirstInGroup, bool isDrawHotSpot, const std::shared_ptr<QPointF> &movingPoint) {
    //QSizeF widgetSize = qp.clipBoundingRect().size();
    qp.save();
    qp.setRenderHints(QPainter::Antialiasing);

    const QColor &color = uiRoi.allocateColor(color_);

    // 画自由图像
    qreal lineWidth = ROI_LINE_WIDTH;
    QPen pen;
    uiRoi.setPenStyle(&pen, color, lineWidth);
    pen.setCapStyle(Qt::PenCapStyle::RoundCap);
    pen.setJoinStyle(Qt::PenJoinStyle::RoundJoin);
    qp.setPen(pen);

    std::vector<QPointF> points;
    if (points_.size() > 0) {
        for(const auto &point: points_) {
            points.push_back(uiRoi.imageToWidget(cv2qt(point)));
        }
        if (movingPoint)
            points.push_back(uiRoi.imageToWidget(*movingPoint));
        //else
        //    points.push_back(uiRoi.imageToWidget(cv2qt(points_.front())));

        bool isAllPointNormal = true;
        for (const QPointF &point : points) {
            if (!qIsFinite(point))
                isAllPointNormal = false;
        }

        if (isAllPointNormal) {
            if(!movingPoint && !static_cast<const UiRoiFreeDraw &>(uiRoi).impl_->isPolyline_)
                qp.drawPolygon(points.data(), (int)points.size());
            else
                qp.drawPolyline(points.data(), (int)points.size());
            //qp.drawPolyline(points.data(), (int)points.size(), Qt::WindingFill);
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
        for (const cv::Point2f &point : points_) {
            const QPointF &qPoint = uiRoi.imageToWidget(cv2qt(point));
            if (qIsFinite(qPoint))
                qp.drawEllipse(qPoint, radius, radius);
        }
    }


    // 画标签文字
    if (!this->text_->empty() && points.size() >= 1) {
        float radian = 0;
        bool drawOnTop = true;
        bool drawOnLeft = false;
        std::vector<QPointF> rotatedPoints;
        rotatedPoints.reserve(points.size());

        QPointF start = points[0];
        if (points.size() >= 2) {
            radian = ::atan2(points[1].y() - points[0].y(), points[1].x() - points[0].x());
            for(const auto &point: points)
                rotatedPoints.push_back(qRotatedCoordinate(QPointF(0, 0), point, -radian));
            start = rotatedPoints[0];
        }
        else {
            for (const auto &point : points)
                rotatedPoints.push_back(point);
        }

        // 根据第二个点的位置, 决定画左侧或右侧
        if (rotatedPoints.size() >= 2) {
            drawOnLeft = (start.x()> rotatedPoints[1].x());
        }
        // 根据第三个点的位置, 决定画上侧或下侧
        if (rotatedPoints.size() >= 3) {
            drawOnTop = (rotatedPoints[2].y() >= 0);
        }

        // 获取最大长度
        int maxLength = 0;
        if (drawOnLeft) {
            for (size_t i = 1; i < rotatedPoints.size(); ++i) {
                const auto &point = rotatedPoints[i];
                if (point.x() < start.x()) {
                    int length = start.x() - point.x();
                    if (length > maxLength) maxLength = length;
                }
            }
        }
        else {
            for (size_t i = 1; i < rotatedPoints.size(); ++i) {
                const auto &point = rotatedPoints[i];
                if (point.x() > start.x()) {
                    int length = point.x() - start.x();
                    if (length > maxLength) maxLength = length;
                }
            }
        }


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
            if (textRect.width() + 18 < maxLength) {
                minFontSize = testFontSize;
            }
            else {
                maxFontSize = testFontSize;
            }
        }
        LOG_DEBUG("textRect = {}", textRect);

        QPointF point = start;
        if (drawOnTop) {
            point.setY(point.y() - textRect.height() - ROI_LABEL_MARGIN);
        }
        else {
            point.setY(point.y() + ROI_LABEL_MARGIN);
        }
        if (drawOnLeft) {
            point.setX(point.x() - textRect.width() - ROI_LABEL_MARGIN - lineWidth);
        }
        else {
            point.setX(point.x() + ROI_LABEL_MARGIN + lineWidth);
        }

        QSize textSize = { textRect.width() + 8, textRect.height() };
        textRect = QRect{ point.toPoint(), textSize };
        // 位置保存到roi对象
        UiRoiFreeDraw *roiFreeDraw = dynamic_cast<UiRoiFreeDraw *>(&uiRoi);
        if (roiFreeDraw != nullptr && isFirstInGroup) {
            if (roiFreeDraw->impl_->textRect_)
                *roiFreeDraw->impl_->textRect_ = textRect;
            else
                roiFreeDraw->impl_->textRect_ = std::make_shared<QRectF>(textRect);
        }

        LOG_DEBUG("textRect = {}", textRect);
        //qp.drawRect(textRect);
        qp.save();
        qp.rotate(radian * 180 / M_PI);
        uiRoi.drawHollowFont(qp, font, text, textRect, color);
        qp.restore();
        //qp.setClipRect(textRect, Qt::ClipOperation::IntersectClip);
    }

    qp.restore();
}

bool RoiFreeDraw::equals(const Roi& other) const {
    RoiFreeDraw* otherFreeDraw = dynamic_cast<RoiFreeDraw*>(const_cast<Roi*>(&other));
    if (otherFreeDraw == nullptr) {
        return false;
    }

    return this->points_ == otherFreeDraw->points_;
}

static std::shared_ptr<Roi> insureRoi(const std::string &roiType, const std::shared_ptr<Roi> &roi) {
    if (roi) {
        if (roiType != roi->roiType_)
            throw std::invalid_argument(fmt::format("roiType not match  = {}, {}", roiType, roi->roiType_));
        return roi;
    }

    auto data = std::make_shared<RoiFreeDraw>(roiType);
    return data;
}


UiRoiFreeDraw::UiRoiFreeDraw(const std::string &roiType, const std::shared_ptr<Roi> &roi)
    : UiRoi(insureRoi(roiType, roi))
    , impl_(new Impl(this)) {
    // 自由绘制格式不需要中心点和旋转

    auto updateWidget = [=](BindingData::EventType eventType, const boost::any &eventValue, const boost::any &src) {
        // 不管 points_ 为何种事件, 都转弯编辑事件上报
        eventType = BindingData::kEdit;
        (void)eventValue;
        impl_->data_->triggerEvent(eventType, boost::any(), (src.empty() ? impl_->data_->triggerSource() : src));
        this->update();
    };

    impl_->data_ = std::dynamic_pointer_cast<RoiFreeDraw>(data_);
    impl_->isPolyline_ = (impl_->data_->roiType_ == "polyline");

    //impl_->eventHolder_ += bindDataToObject(static_cast<BindingData *>(this), static_cast<BindingData *>(&impl_->data_->boundVars_), [=]() {}, updateWidget);
    impl_->eventHolder_ += bindDataToObject(static_cast<BindingData *>(this), static_cast<BindingData *>(&impl_->data_->points_), [=]() {}, updateWidget);
    impl_->eventHolder_ += bindDataToObject(static_cast<BindingData *>(this), static_cast<BindingData *>(&impl_->data_->color_), [=]() {}, updateWidget);
    impl_->eventHolder_ += bindDataToObject(static_cast<BindingData *>(this), static_cast<BindingData *>(&impl_->data_->text_), [=]() {}, updateWidget);
}


UiRoiFreeDraw::~UiRoiFreeDraw() {
    impl_->eventHolder_.clear();
}


bool UiRoiFreeDraw::isOnObject(const QPointF &pos, Qt::CursorShape &mouseDirection) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || layerManager->isLayerToolDisabled(this))
        return false;

    const auto &data = impl_->data_;
    if (data->hasEmptyAttitudes())
        return false;

    // 判断是否落在热点区域
    if (impl_->movingPoint_ || data->points_.size() == 0) {
        mouseDirection = Qt::CrossCursor;
    }
    else if (impl_->isOnCorner(pos, nullptr)) {
        mouseDirection = Qt::OpenHandCursor;
    }
    // 判断是否落在边长区域
    else if (impl_->isOnBorder(pos, nullptr, nullptr)) {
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

void UiRoiFreeDraw::paint(QPainter &qp, bool isDrawHotSpot) {
    if (!impl_->data_ || !impl_->data_->isInitialized_)
        return;
    const std::vector<std::shared_ptr<Roi>> &rois = impl_->data_->getExtRoiByAttitude();

    bool isFirst = true;
    for (const std::shared_ptr<Roi> &roi : rois) {
        // (优化) 借用下本对象, 临时替换克隆对象的数据
        std::shared_ptr<LayerTool> layerTool = this->data_;
        this->data_ = roi;
        OnScopeExit onScopeExit([&] { this->data_ = layerTool; });

        // 绘画本组roi
        roi->isFirstInArray_ = isFirst;
        std::dynamic_pointer_cast<RoiFreeDraw>(roi)->paint(*this, qp,
            isFirst,
            isDrawHotSpot,
            impl_->movingPoint_);
        isFirst = false;
    }
}

bool UiRoiFreeDraw::Impl::isOnHotSpot_text(const QPointF &pos) const {

    if (!this->textRect_)
        return false;

    const auto &data = this->data_;
    const auto &points = data->points_;
    if (points.size() <= 1)
        return false;

    double radian = 0;
    const auto &start = points[0];
    if (data->points_.size() >= 2) {
        radian = ::atan2(points[1].y - points[0].y, points[1].x - points[0].x);
    }


    // 注意 textRect_ 相对于窗口的旋转后的坐标

    // 相对于窗口摆正后的坐标
    QPointF textPos = qRotatedCoordinate(QPointF(0, 0), this->textRect_->topLeft(), radian);
    // 相对于原图摆正后的坐标
    textPos = thiz_->widgetToImage(textPos);

    // 相对于roi摆正后的坐标
    textPos = qRotatedCoordinate(cv2qt(start), textPos, -radian);

    QPointF pos2 = qRotatedCoordinate(cv2qt(start), pos, -radian);
    QRectF rextRect = { textPos, thiz_->widgetToImage(this->textRect_->size()) };

    LOG_DEBUG("textRect_ = {}, {}, {}", rextRect, pos, pos2);
    LOG_DEBUG("rextRect.isOnObject(pos) = {}", rextRect.contains(pos2));

    if (rextRect.contains(pos2))
        return true;

    return false;
}

bool UiRoiFreeDraw::Impl::isOnCorner(const QPointF &pos, size_t *cornerIndex) const {
    // 计算鼠标所在何处边沿
    double r = thiz_->widgetToImage(ROI_MASK_MARGIN); // 角度热点区域的半径的平方
    double r2 = r * r;
    const auto &data = this->data_;
    for (size_t i = 0; i < data->points_.size(); ++i) {
        const cv::Point2f &point = data->points_[i];
        if (qDistance2(pos, cv2qt(point)) <= r2) {
            if(cornerIndex != nullptr) *cornerIndex = i;
            return true;
        }
    }
    return false;
}

bool UiRoiFreeDraw::Impl::isOnBorder(const QPointF & pos, size_t *startIndex, size_t *endIndex) const {
    const auto &data = this->data_;

    size_t size = data->points_.size();
    if (size < 3) return false;     // 有效图形至少三个点.
    if (this->isPolyline_) --size;  // 不封闭区间, 最后一个点不检测

    double halfBorder = thiz_->widgetToImage(ROI_MASK_MARGIN + ROI_LINE_WIDTH / 2);
    for (size_t i = 0; i < size; ++i) {
        // 由两个点构造一个线段区域
        const cv::Point2f &start = data->points_[i];
        const cv::Point2f &end = data->points_[(i + 1) % data->points_.size()];
        double radian = ::atan2(end.y - start.y, end.x - start.x);

        // 让线段转圈到躺平
        QPointF end_ = qRotatedCoordinate(cv2qt(start), cv2qt(end), -radian);
        QPointF pos_ = qRotatedCoordinate(cv2qt(start), pos, -radian);

        LOG_DEBUG("ttt ppp = {}, {}, {}, {}, {}\n", start, end, end_, pos, pos_);

        QRectF rect = QRectF(start.x,
                             start.y - halfBorder,
                             end_.x() - start.x,
                             halfBorder * 2);

        if (rect.contains(pos_)) {
            if (startIndex != nullptr) *startIndex = i;
            if (endIndex != nullptr) *endIndex = (i + 1) % data->points_.size();
            return true;
        }
    }

    return false;
}

void UiRoiFreeDraw::Impl::showPosition() {
    std::string text;
    bool first = true;
    for (const auto &point : data_->points_) {
        if(first)
            text += fmt::format("{:.3f}", point);
        else
            text += fmt::format(",{:.3f}", point);
        first = false;
    }

    thiz_->showStatusMessage(QString::fromStdString(text), 3000);
}

// ==================================================
// 接口1: 新建自由绘制ROI初始化流程(对应原Promise版本runInitialize)
// ==================================================
void UiRoiFreeDraw::runInitialize() {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return;

    impl_->hasSingleClickTime_ = false;
    impl_->hasDoubleClickTime_ = false;
    impl_->movingPoint_.reset();

    // 鼠标双击事件
    impl_->singleClickTime_ = std::make_shared<std::shared_ptr<std::chrono::steady_clock::time_point>>();
    impl_->doubleClickTime_ = std::make_shared<std::shared_ptr<std::chrono::steady_clock::time_point>>();

    m_state = FreeDrawState::WaitForFirstPoint;
    run_mode_ = RunMode::Init;

    layerManager->setFocusedLayerTool(this);
    this->widget()->grabMouse(Qt::CrossCursor);
    this->update();
}

// ============================================================
// handleInitEvents: switch(m_state) 分发(两阶段: WaitForFirstPoint → AddingPoints)
// ============================================================
bool UiRoiFreeDraw::handleInitEvents(QEvent *event) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return false;

    switch (m_state) {
        // ---------- 第一阶段: 等待首点 ----------
        case FreeDrawState::WaitForFirstPoint: {
            if (event->type() == QEvent::HoverMove || event->type() == QEvent::MouseMove) {
                this->widget()->setCursor(Qt::CrossCursor);
                return true;
            }

            const auto waitMouseButtonPress = [this](QEvent *event) {
                const auto *mouseEvent = dynamic_cast<QMouseEvent *>(event);
                if (!mouseEvent) return false;

                if (mouseEvent->buttons().testFlag(Qt::LeftButton)) {
                    // 检测鼠标位置落在控件之内
                    QPoint pos = getMousePos(event);
                    bool isOnWidget = this->widget()->rect().contains(pos);
                    if (!isOnWidget) return true;   // 点在控件外: 继续等待

                    // 落首个顶点
                    impl_->data_->isInitialized_ = true;
                    insertPoint(impl_->data_->points_.size(), widgetToImage(mouseEvent->pos()));
                    impl_->showPosition();
                    this->update();
                    m_state = FreeDrawState::AddingPoints;
                }
                else {
                    // 非左键: 取消创建
                    cancelInit();
                }
                return true;
            };
            if (event->type() == QEvent::MouseButtonPress) {
                return waitMouseButtonPress(event);
            }

            return false;
        }

        // ---------- 第二阶段: 逐点添加 ----------
        case FreeDrawState::AddingPoints: {
            // 鼠标移动, 根据位置设置鼠标形状
            const auto onMoving = [this](QEvent *event) {
                const QPointF &pos = widgetToImage(getMousePos(event));

                // 设定移动中的顶点
                this->widget()->setCursor(Qt::CrossCursor);
                this->impl_->movingPoint_ = std::make_shared<QPointF>(pos);
                impl_->showPosition();
                this->update();
                return true;
            };
            if (event->type() == QEvent::HoverMove || event->type() == QEvent::MouseMove) {
                return onMoving(event);
            }

            // 达到三个点以上, 允许绘制结束
            auto onFinished = [this](QEvent *event) {
                const auto *mouseEvent = dynamic_cast<QMouseEvent *>(event);
                if (!mouseEvent) return;

                if (impl_->data_->points_.size() < 3) {
                    return;
                }

                PTI;
                // 清除移动中的顶点
                this->impl_->movingPoint_.reset();
                impl_->showPosition();
                this->update();
                finishInit();
            };

            // 鼠标单击事件处理
            static constexpr int DOUBLE_CLICK_TIME_MS = 500;
            if (event->type() == QEvent::MouseButtonPress) {
                const auto *mouseEvent = dynamic_cast<QMouseEvent *>(event);
                if (!mouseEvent) return false;
                const QPointF &pos = widgetToImage(mouseEvent->pos());

                if (mouseEvent->buttons().testFlag(Qt::LeftButton)) {
                    if (*impl_->doubleClickTime_
                        && std::chrono::steady_clock::now() - **impl_->doubleClickTime_ < std::chrono::milliseconds(DOUBLE_CLICK_TIME_MS)) {
                        // 双击时间间隔内, 不做处理
                    }
                    else {
                        // 增加一个顶点
                        *impl_->singleClickTime_ = std::make_shared<std::chrono::steady_clock::time_point>(std::chrono::steady_clock::now());
                        insertPoint(impl_->data_->points_.size(), pos);
                        impl_->showPosition();
                        this->update();
                        return true;
                    }
                }
                else {
                    // 非左键(如右键): 尝试结束绘制
                    onFinished(event);
                    return true;
                }
            }

            // 鼠标双机事件处理
            if (event->type() == QEvent::MouseButtonDblClick) {
                *impl_->doubleClickTime_ = std::make_shared<std::chrono::steady_clock::time_point>(std::chrono::steady_clock::now());

                if (*impl_->singleClickTime_ &&
                    std::chrono::steady_clock::now() - **impl_->singleClickTime_ < std::chrono::milliseconds(DOUBLE_CLICK_TIME_MS)) {
                    // 双击时间间隔内, 去除最后的单击处理
                    size_t size = impl_->data_->points_.size();
                    if (size > 0) {
                        erasePoint(size - 1);
                        impl_->showPosition();
                        this->update();
                    }
                }
                onFinished(event);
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
// finishInit(创建成功兜底): 释放鼠标 → 触发 kInit → 光标绕行 → 进入编辑态
// 对应原始首 finally 的成功分支 + then(triggerEvent→runWorkaroundMaskCursor→runEdit)
// ============================================================
void UiRoiFreeDraw::finishInit() {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();

    this->widget()->releaseMouse();
    this->widget()->setCursor(Qt::ArrowCursor);
    layerManager->setFocusedLayerTool(nullptr);
    layerManager->clearInitialingTask();

    this->triggerEvent(BindingData::kInit);
    impl_->hasSingleClickTime_ = false;
    impl_->hasDoubleClickTime_ = false;

    // 光标绕行 workaround(同步显示遮罩, 首次移动后自毁)
    runWorkaroundMaskCursor(Qt::ArrowCursor);

    // 进入可编辑态
    runEdit();
}

// ============================================================
// cancelInit(创建失败兜底): 非左键取消 / 异常中止
// 对应原始外层 finally 的 remove 分支 + 首 finally 的清理
// ============================================================
void UiRoiFreeDraw::cancelInit() {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();

    // 如果正在初始绘制移动中被打断且点数<3, 清除所有已加的点(对齐首 finally 逻辑)
    if (impl_->movingPoint_) {
        if (impl_->data_->points_.size() < 3) {
            clearPoints();
        }
        impl_->movingPoint_.reset();
    }

    this->widget()->releaseMouse();
    this->widget()->setCursor(Qt::ArrowCursor);

    layerManager->setFocusedLayerTool(nullptr);
    layerManager->clearInitialingTask();
    layerManager->remove(this);

    m_state = FreeDrawState::Idle;
    impl_->hasSingleClickTime_ = false;
    impl_->hasDoubleClickTime_ = false;
}

// 绘制完可编辑状态
void UiRoiFreeDraw::runEdit() {
    run_mode_ = RunMode::Edit;
    m_state = FreeDrawState::Idle;
}

// ============================================================
// handleEditEvents: switch(m_state) 分发(Idle 悬停命中)
// 拖拽态 DraggingMove / DraggingResize 已在 handleEvent 中直接路由到 handleMove / handleResize
// ============================================================
bool UiRoiFreeDraw::handleEditEvents(QEvent *event) {
    if (data_->isRef_ || this->isReadonly_) return false;
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return false;

    switch (m_state) {

        case FreeDrawState::Idle: {
            // 鼠标移动, 根据位置设置鼠标形状
            const auto onMoving = [this](QEvent *event) {
                const QPointF &pos = widgetToImage(getMousePos(event));

                // 判断是否落在热点区域
                Qt::CursorShape mouseDirection = Qt::ArrowCursor;
                if (isOnObject(pos, mouseDirection))
                    this->widget()->setCursor(mouseDirection);

                return true;
            };
            if (event->type() == QEvent::HoverMove || event->type() == QEvent::MouseMove) {
                return onMoving(event);
            }

            if (event->type() != QEvent::MouseButtonPress) {
                return false;
            }

            // 鼠标点击, 根据位置判断进入其他状态
            const auto waitMouseButtonPress = [this, layerManager](QEvent *event) {
                if (getData()->hasEmptyAttitudes()) {
                    return false; // 空姿态就不要操作了
                }

                const auto *mouseEvent = dynamic_cast<QMouseEvent *>(event);
                if (!mouseEvent) return false;
                QPointF pos = widgetToImage(mouseEvent->pos());

                // 判断是否落在热点区域
                size_t cornerIndex = 0;
                size_t startIndex = 0;
                size_t endIndex = 0;
                if (impl_->isOnCorner(pos, &cornerIndex)) {
                    if (mouseEvent->buttons().testFlag(Qt::RightButton)) {
                        runCornerContextMenu(mouseEvent->pos(), cornerIndex);
                        return true;
                    }
                    else if (mouseEvent->buttons().testFlag(Qt::LeftButton)) {
                        runResize(pos, cornerIndex);
                        return true;
                    }
                }
                // 判断是否落在边长区域
                else if (impl_->isOnBorder(pos, &startIndex, &endIndex)) {
                    if (mouseEvent->buttons().testFlag(Qt::RightButton)) {
                        runBorderContextMenu(mouseEvent->pos(), startIndex, endIndex);
                        return true;
                    }
                    else if (mouseEvent->buttons().testFlag(Qt::LeftButton)) {
                        runMove(pos);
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

        default: {
            return false;
        }
    }
}

// ============================================================
// runCornerContextMenu: 顶点右键菜单(原 Promise 返回 → void, 回调同步执行)
// ============================================================
void UiRoiFreeDraw::runCornerContextMenu(const QPointF &mousePos, size_t cornerIndex) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return;

    Q_UNUSED(mousePos);
    runContextMenu(mousePos, [=](QMenu *menu, const FnAddMenu &addMenu) {
        menu->addSeparator();
        QAction *actionDelete = menu->addAction(QIcon(QPixmap(":/icons/remove_point.png")), tr("Delete the point"));
        addMenu(actionDelete, [=] {
            erasePoint(cornerIndex);
            layerManager->notifyMove(this);
        });
    });
}

// ============================================================
// runBorderContextMenu: 边右键菜单(Add point / 切换旋转模式)
// ============================================================
void UiRoiFreeDraw::runBorderContextMenu(const QPointF &mousePos, size_t startIndex, size_t endIndex) {
    Q_UNUSED(startIndex);
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return;

    runContextMenu(mousePos, [=](QMenu *menu, const FnAddMenu &addMenu) {
        menu->addSeparator();
        QAction *actionAdd = menu->addAction(QIcon(QPixmap(":/icons/add_point.png")), tr("Add a point"));
        addMenu(actionAdd, [=] {
            QPointF pos = widgetToImage(mousePos);
            insertPoint(endIndex, pos);
            layerManager->notifyMove(this);
        });

        menu->addSeparator();
        QString rotateFlag = "";
        QIcon iconC;
        if (impl_->moveType_ == 0) {
            rotateFlag = tr("Enable Rotate Points");
            iconC = QIcon(QPixmap(":/icons/refresh.png"));
        }
        else {
            rotateFlag = tr("Disable Rotate Points");
            iconC = QIcon(QPixmap(":/icons/select_full.png"));
        }

        QAction *actionAdd2 = menu->addAction(iconC, rotateFlag);
        addMenu(actionAdd2, [=] {
            if (impl_->moveType_ == 0) {
                impl_->moveType_ = 1;
            }
            else {
                impl_->moveType_ = 0;
            }

            layerManager->notifyMove(this);
        });
    });
}

// ============================================================
// runMove: 状态初始化——快照顶点, grabMouse, 进入 DraggingMove
// moveType_==0 → 整体平移; moveType_==1 → 质心旋转(通过右键菜单切换)
// ============================================================
void UiRoiFreeDraw::runMove(const QPointF &mousePos) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return;

    impl_->oldPoints_ = impl_->data_->points_;
    impl_->dragStartImagePos_ = mousePos;

    layerManager->setFocusedLayerTool(this);
    this->widget()->grabMouse(Qt::SizeAllCursor);
    m_state = FreeDrawState::DraggingMove;
}

bool UiRoiFreeDraw::handleMoveEvent(QEvent *event) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return false;

    switch (event->type()) {
        case QEvent::MouseMove: {
            // 鼠标移动, 旋转本组件
            const auto waitMouseMove = [this, layerManager](QEvent *event) {
                const auto *mouseEvent = dynamic_cast<QMouseEvent *>(event);
                if (!mouseEvent) return false;

                const QPointF &pos = widgetToImage(mouseEvent->pos());
                auto diff = (pos - impl_->dragStartImagePos_);

                {
                    auto onScopeExit = this->data_->scopedTriggerSource(Widget::kFromConfigRois);
                    if (impl_->moveType_ == 0) {
                        // 整体平移
                        for (size_t i = 0; i < impl_->data_->points_.size() && i < impl_->oldPoints_.size(); ++i) {
                            impl_->setPoint(i, cv2qt(impl_->oldPoints_[i]) + diff, false);
                        }
                    }
                    else {
                        // 质心旋转
                        std::vector<cv::Point2f> contour;
                        for (size_t id = 0; id < impl_->data_->points_.size() && id < impl_->oldPoints_.size(); ++id) {
                            contour.push_back(impl_->oldPoints_[id]);
                        }
                        cv::Moments m = cv::moments(contour);
                        cv::Point2f centroid(m.m10 / m.m00, m.m01 / m.m00);

                        double angle = impl_->calculateAngle(centroid, qt2cv(impl_->dragStartImagePos_), centroid, qt2cv(pos));
                        std::vector<QPointF> dstpolygon;
                        impl_->rotatePolygon(contour, centroid, angle, dstpolygon);
                        for (size_t i = 0; i < dstpolygon.size() && i < impl_->oldPoints_.size(); ++i) {
                            impl_->setPoint(i, dstpolygon[i], false);
                        }
                    }

                    impl_->data_->points_.triggerEvent(BindingData::kEdit);
                }

                layerManager->notifyMove(this);
                impl_->showPosition();
                this->update();
                return true;
            };
            return waitMouseMove(event);
        }

        case QEvent::MouseButtonRelease: {
            this->widget()->releaseMouse();
            m_state = FreeDrawState::Idle;
            layerManager->notifyMove(this);
            layerManager->setFocusedLayerTool(nullptr);
            return true;
        }

        default: {
            return false;
        }
    }
}

// ============================================================
// runResize: 状态初始化——快照被拖顶点, grabMouse, 进入 DraggingResize
// ============================================================
void UiRoiFreeDraw::runResize(const QPointF &mousePos, size_t cornerIndex) {
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return;

    impl_->oldCorner_ = impl_->data_->points_[impl_->cornerIndex_];
    impl_->dragStartImagePos_ = mousePos;
    impl_->cornerIndex_ = cornerIndex;

    layerManager->setFocusedLayerTool(this);
    this->widget()->grabMouse(Qt::ClosedHandCursor);
    m_state = FreeDrawState::DraggingResize;
}

bool UiRoiFreeDraw::handleResizeEvent(QEvent *event) {
    // 尺寸拉伸状态
    const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
    if (!layerManager || !this->widget()) return false;

    switch (event->type()) {
        // 鼠标移动, 拉伸
        case QEvent::MouseMove: {
            const auto waitMouseMove = [this, layerManager](QEvent *event) {
                const auto *mouseEvent = dynamic_cast<QMouseEvent *>(event);
                if (!mouseEvent) return false;

                const QPointF &pos = widgetToImage(mouseEvent->pos());
                auto diff = (pos - impl_->dragStartImagePos_);
                setPoint(impl_->cornerIndex_, cv2qt(impl_->oldCorner_) + diff);

                layerManager->notifyMove(this);
                impl_->showPosition();
                this->update();
                return true;
            };
            return waitMouseMove(event);
        }

        // 鼠标松开
        case QEvent::MouseButtonRelease: {
            this->widget()->releaseMouse();
            m_state = FreeDrawState::Idle;
            layerManager->notifyMove(this);
            layerManager->setFocusedLayerTool(nullptr);
            return true;
        }

        default: {
            return false;
        }
    }
}

void UiRoiFreeDraw::insertPoint(size_t offset, const QPointF &point) {

    auto onScopeExit = this->data_->scopedTriggerSource(Widget::kFromConfigRois);

    // 转换为不含姿态调整的位置
    //const std::shared_ptr<Attitude> &attitude = impl_->data_->getAttitude0();
    //const cv::Point2f &pt = cvRemoveAttitude(qt2cv(point), *attitude);
    const cv::Point2f &pt = qt2cv(point);

    if (offset == impl_->data_->points_.size())
        impl_->data_->points_.push_back(pt);
    else
        impl_->data_->points_.insert(impl_->data_->points_.begin() + offset, pt);

    //data_->set("height", roiToWidget(height_));
}

void UiRoiFreeDraw::erasePoint(size_t offset) {
    auto onScopeExit = this->data_->scopedTriggerSource(Widget::kFromConfigRois);
    impl_->data_->points_.erase(impl_->data_->points_.begin() + offset);
}

void UiRoiFreeDraw::clearPoints() {
    auto onScopeExit = this->data_->scopedTriggerSource(Widget::kFromConfigRois);
    impl_->data_->points_.clear();
}


void UiRoiFreeDraw::Impl::setPoint(size_t offset, const QPointF &point, bool isTriggerEvent) {
    // 转换为不含姿态调整的位置
    //const std::shared_ptr<Attitude> &attitude = impl_->data_->getAttitude0();
    //const cv::Point2f &pt = cvRemoveAttitude(qt2cv(point), *attitude);
    const cv::Point2f &pt = qt2cv(point);

    if (this->data_->points_[offset] != pt) {
        this->data_->points_[offset] = pt;

        if (isTriggerEvent)
            this->data_->points_.triggerEvent(BindingData::kEdit);
        //data_->set("height", roiToWidget(height_));
    }
}

double UiRoiFreeDraw::Impl::calculateAngle(const cv::Point2f& line1Start, const cv::Point2f& line1End, const cv::Point2f& line2Start, const cv::Point2f& line2End) {
    // 转换为向量
    cv::Vec2f vec1(line1End.x - line1Start.x, line1End.y - line1Start.y);
    cv::Vec2f vec2(line2End.x - line2Start.x, line2End.y - line2Start.y);

    // 计算点积和模长
    double dotProduct = vec1[0] * vec2[0] + vec1[1] * vec2[1];
    double norm1 = sqrt(vec1[0] * vec1[0] + vec1[1] * vec1[1]);
    double norm2 = sqrt(vec2[0] * vec2[0] + vec2[1] * vec2[1]);

    // 计算夹角(弧度)
    double cosTheta = dotProduct / (norm1 * norm2);
    double angleRad = acos(cosTheta);

    // 转换为角度(0~180度)
    return angleRad * 180.0 / CV_PI;
}

// 旋转多边形
std::vector<cv::Point2f> UiRoiFreeDraw::Impl::rotatePolygon(const std::vector<cv::Point2f>& polygon, const cv::Point2f& center, float angleDeg) {

    cv::Mat rotMat = cv::getRotationMatrix2D(center, angleDeg, 1.0);

    // 转换输入格式
    cv:: Mat srcPoints(1, polygon.size(), CV_32FC2);
    for (size_t i = 0; i < polygon.size(); ++i) {
        srcPoints.at<cv::Vec2f>(0, i) = cv::Vec2f(polygon[i].x, polygon[i].y);
    }

    // 执行旋转
    cv::Mat dstPoints;
    cv::transform(srcPoints, dstPoints, rotMat);

    // 转换输出格式
    std::vector<cv::Point2f> rotatedPolygon;
    for (int i = 0; i < dstPoints.cols; ++i) {
        cv::Vec2f p = dstPoints.at<cv::Vec2f>(0, i);
        rotatedPolygon.emplace_back(p[0], p[1]);
    }
    return rotatedPolygon;
}

void UiRoiFreeDraw::Impl::rotatePolygon(const std::vector<cv::Point2f>& polygon, const cv::Point2f& center, float angleDeg, std::vector<QPointF>& dstpolygon) {
    auto rotatePoint = [](const cv::Point2f & point, const cv::Point2f & center, double angleDeg){
        // 角度转弧度
        double angleRad = angleDeg * CV_PI / 180.0;

        // 计算相对中心点的偏移
        float x = point.x - center.x;
        float y = point.y - center.y;

        // 应用旋转公式
        float xRot = x * cos(angleRad) - y * sin(angleRad) + center.x;
        float yRot = x * sin(angleRad) + y * cos(angleRad) + center.y;

        return cv::Point2f(xRot, yRot);
    };

    dstpolygon.clear();
    for (int idx = 0; idx < polygon.size(); ++idx) {
        cv::Point2f rotated = rotatePoint(polygon[idx], center, angleDeg);
        dstpolygon.push_back(cv2qt(rotated));
    }
}

void UiRoiFreeDraw::setPoint(size_t offset, const QPointF &point) {
    auto onScopeExit = this->data_->scopedTriggerSource(Widget::kFromConfigRois);
    impl_->setPoint(offset, point, true);
}