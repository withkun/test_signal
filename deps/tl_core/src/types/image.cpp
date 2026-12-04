#include "types/image.h"
#include "devices/camera.h"
#include "types/vlist.h"
#include "utils/debug.h"
#include "utils/singleton.h"
#include "utils/qt_utils.h"
#include "utils/format.h"
#include "utils/var_type.h"
#include "utils/any_pro.h"
#include "utils/log.h"
#include "ui/roi/roi_rectangle.h"
#include "app/cheat_code.h"

static nlohmann::json imageToJson(const anypro::any &variant) {
    const Image *value = anypro::rawCastPointer<Image>(variant);
    nlohmann::json json = nlohmann::json::object();

    // 防止递归导出
    auto treeRecord = VarTreeRecord::record(value, variant.type().raw_type());
    if (!treeRecord)
        return {};

    auto image = value->image_.get();
    if (value == nullptr || image.empty()) {
        json["image"] = nullptr;
    }
    else {
        //json["time"] = toString(value->time_);
        json["image"] = {
            { "width",  image.cols },
            { "height", image.rows }
        };
    }
    return json;
}


// 图像数据
AP_REGISTRATION{
    //rttrRegisterVList<VList<std::shared_ptr<Image>>>("VListImage");

    anypro::registration::class_<Image>("Image")
        .constructor<>()
        .property_readonly("width", &Image::width)
        .property_readonly("height", &Image::height)
        .property("mat", [](Image *image) {
                return image->image_.get(); 
            }, [](Image *image, const cv::Mat &mat) {
                image->image_.set(mat);
            })
        .property_readonly("pcl", [](Image *image) {
                return image->pointCloud_.get();
            })
        .property_readonly("time", [](Image* image) {
            return  image->photoInfo().time_;
        })
        .method("getLocalCS", &Image::getCalibObj)
        .method("setLocalCS", &Image::setCalibObj)
        .method("getDevName", &Image::getDevName)    
        //.property_readonly("time", &Image::time_)
    ;

    registerVarOp<Image>()
        .toJson(imageToJson);
}

Image::Image()
    : BindingData(LOC)
    , calibObj_(nullptr)
    , localCS_(nullptr)
{
    LOG_DEBUG("Image count = {}", DEBUG_INSTANCE_COUNT(Image));
    DEBUG_INSTANCE_NEW(Image);
}

Image::Image(cv::Point2f org, cv::Point2f pivotPt, double angle)
    : BindingData(LOC)
    , calibObj_(nullptr)
    , localCS_(nullptr)
{
    localCS_ = std::make_shared<CCalibObjLocal>();
    if (localCS_)
        localCS_->init(org, pivotPt, angle, true);

    LOG_DEBUG("Image count = {}", DEBUG_INSTANCE_COUNT(Image));
    DEBUG_INSTANCE_NEW(Image);
}

Image::Image(std::shared_ptr<RoiRectangle>& roi)
    : BindingData(LOC)
    , calibObj_(nullptr)
    , localCS_(nullptr)
{
    if (roi)
    {
        cv::Point2f roiCenter = roi->center_.getValue();
        double      roiAngle = roi->radian_.getValue() * 180 / CV_PI;  //单位：角度

        try {
            //得到ROI对应的旋转矩形
            cv::RotatedRect rr = roi->minAreaRect();

            //旋转矩形的顶点
            cv::Point2f roiVertex[4];  //0-3：bottomLeft,topLeft,topRight,bottomRight。与ROI的角度和方向相关
            rr.points(roiVertex);
            cv::Point2f orgPt = roiVertex[1];

            localCS_ = std::make_shared<CCalibObjLocal>();
            if (localCS_)
                localCS_->init(orgPt, roiCenter, roiAngle, true);
        }
        catch (cv::Exception& ex)
        {
            LOG_NOTIFY("cv::Exception. err={}.\n", ex.what());
        }
    }
    else {
        LOG_NOTIFY("roi is invalid.\n");
    }

    LOG_DEBUG("Image count = {}", DEBUG_INSTANCE_COUNT(Image));
    DEBUG_INSTANCE_NEW(Image);
}


Image::Image(const Image &image) 
    : Image(image.image_, image.photoInfo_, image.calibObj_)
{
    pointCloud_ = image.pointCloud_;
    localCS_ = image.localCS_;
    LOG_DEBUG("Image count = {}", DEBUG_INSTANCE_COUNT(Image));
    DEBUG_INSTANCE_NEW(Image);
}

Image::Image(const std::shared_ptr<Image>& ptr) 
    : BindingData(LOC) {
    if (ptr) {
        image_ = ptr->image_;
        photoInfo_ = ptr->photoInfo_;
        calibObj_ = ptr->calibObj_;
        pointCloud_ = ptr->pointCloud_;
        localCS_ = ptr->localCS_;
    }
    LOG_DEBUG("Image count = {}", DEBUG_INSTANCE_COUNT(Image));
    DEBUG_INSTANCE_NEW(Image);
}

Image::Image(const cv::Mat &image,
    const stPhotoInfo& photoInfo,
    std::shared_ptr<CCalibObj> calibObj)
    : BindingData(LOC)
    , image_(image)
    , photoInfo_(photoInfo)
    , calibObj_(calibObj)
    , localCS_(nullptr)
{

    LOG_DEBUG("Image count = {}", DEBUG_INSTANCE_COUNT(Image));

    DEBUG_INSTANCE_NEW(Image);
}

Image::~Image() {
    DEBUG_INSTANCE_DELETE(Image);
}


bool Image::operator==(const Image &right) const {
    return this->image_.get().data == right.image_.get().data
        && this->photoInfo_ == right.photoInfo_;
}


void Image::photoInfo(const stPhotoInfo& photoInfo)
{
    photoInfo_ = photoInfo;
}
// 转成json对象
nlohmann::json saveImageToJson(const Image &image2) {
    nlohmann::json json;
    auto image = image2.image_.get();
    if (image.empty()) {
        json["image"] = nullptr;
    }
    else {
        //json["time"] = toString(value->time_);
        json["image"] = {
            { "width",  image.cols },
            { "height", image.rows }
        };
    }
    return json;
}

//// 由json对象构建
//std::shared_ptr<cv::Mat> newImageFromJson(const nlohmann::json &json) {
//    return std::shared_ptr<cv::Mat>(new cv::Mat());
//}


cv::Mat imageRead(const std::string &path, int flags) {
    ResultEx<std::vector<char>> result = readBinaryFile(QString::fromStdString(path));
    if (result) {
        return cv::imdecode(result.object_, flags);
    }
    return cv::Mat();
}


std::ostream &operator <<(std::ostream &out, const Image &val) {
    std::shared_ptr<CameraDevice> camera = val.photoInfo_.camera_.lock();
    cv::Mat image = val.image_.get();
    return out << fmt::format("[{}x{},{},{},{},{},{}]",
        image.cols,
        image.rows,
        val.photoInfo_.time_.toDateTimeString(),
        (camera ? camera->name() : "null"),
        val.photoInfo_.index_,
        val.photoInfo_.position_,
        reinterpret_cast<const void *>(&val.image_));
}

//根据roi抠图，生成一个新的image对象，同时生成一个本地坐标系
//roi的角度单位为弧度，逆时针为-，顺时针为+
std::shared_ptr<Image> Image::roiGrabCut(std::shared_ptr<RoiRectangle>& roi)
{
    std::shared_ptr<Image> newImg = nullptr;

    if (!roi)
    {
        LOG_NOTIFY("roi is invalid.\n");
        return newImg;
    }

    newImg = std::make_shared<Image>();

    newImg->photoInfo_ = this->photoInfo_;
    newImg->photoInfo_.time_ = now();
    LOG_INFO("roiGrabCut = {}", newImg->photoInfo_.time_.toDateTimeMsString());
    newImg->setDevName(this->getDevName());

    cv::Point2f roiCenter = roi->center_.getValue();
    double      roiAngle = roi->radian_.getValue() * 180 / CV_PI;  //单位：角度
    cv::Size    roiSize = roi->size_.getValue();

    try {
        /*
        *   1.得到ROI对应的旋转矩形
        */
        cv::RotatedRect rr = cv::RotatedRect(roiCenter, roiSize, roiAngle);

        //旋转矩形的顶点
        cv::Point2f roiVertex[4];  //0-3：bottomLeft,topLeft,topRight,bottomRight。与ROI的角度和方向相关
        rr.points(roiVertex);

        cv::Point2f orgPnt1 = roiVertex[1];
        LOG_DEBUG("-- LocalCS: org({:.2f},{:.2f}) center({:.2f},{:.2f}), angle({:.2f}, Size({},{}).\n"
            , orgPnt1.x, orgPnt1.y
            , roiCenter.x, roiCenter.y
			, roiAngle, roiSize.width, roiSize.height);

        LOG_DEBUG("-- LocalCS: BL({:.2f},{:.2f}) TL({:.2f},{:.2f}) TR({:.2f},{:.2f}),BR({:.2f},{:.2f})).\n"
            , roiVertex[0].x, roiVertex[0].y
            , roiVertex[1].x, roiVertex[1].y
            , roiVertex[2].x, roiVertex[2].y
            , roiVertex[3].x, roiVertex[3].y
        );

        float x, y, w, h;
        /*
        *   2.最大化roi旋转时对应的图像，这样才不会丢数据
        */
        x = rr.center.x - rr.size.width / 2;
        y = rr.center.y - rr.size.height / 2;
        w = rr.size.width;
        h = rr.size.height;
        cv::Rect2f originalRect = { x ,y, w, h };  //摆正的ROI

        cv::Rect2f boundingRect = rr.boundingRect();  //ROI的外接矩形
        x = std::min(boundingRect.x, originalRect.x);
        y = std::min(boundingRect.y, originalRect.y);
        w = std::max(boundingRect.br().x, originalRect.br().x) - x;
        h = std::max(boundingRect.br().y, originalRect.br().y) - y;
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        cv::Mat image = image_.get();
        if ((w + x) > image.cols) w = image.cols - x;
        if ((h + y) > image.rows) h = image.rows - y;

        cv::Rect2f rotateRect = { x,y,w,h };  //旋转变换不丢失数据的矩形
        cv::Mat maxRoiImg = image(rotateRect).clone();
        //cv::rectangle(image_, rotateRect, cv::Scalar(255, 0, 255), 1);
        /*
        *   3.ROI外接矩形作为一个本地坐标系，以矩形中心为支点进行旋转。
        */

        //ROI为坐标系必须以roiVertex[1]作为原点。这样ROI摆正后，这点就位于左上角了，作为图像坐标系的原点
        cv::Point2f orgPt = roiVertex[1]; 
        newImg->initLCS(orgPt, roiCenter, roiAngle, false);

        //求在新坐标系的图像
        cv::Mat hRoiImg;
        if (newImg->getLCS())
            newImg->getLCS()->warpAffine(maxRoiImg, hRoiImg);
        /*
        *   4.根据摆正后图像按roi大小进行抠图。
        */
        w = roiSize.width;
        h = roiSize.height;
        x = (hRoiImg.cols - w) / 2;
        y = (hRoiImg.rows - h) / 2;
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        if ((w + x) > hRoiImg.cols) w = hRoiImg.cols - x;
        if ((h + y) > hRoiImg.rows)   h = hRoiImg.rows - y;
        cv::Rect roiRect(x, y, w, h);
        newImg->image_ = hRoiImg(roiRect).clone();
    }

    catch (cv::Exception& ex)
    {
        LOG_NOTIFY("OpenCV异常.err={}.\n", ex.what());
    }
    return newImg;

}

//根据roi生成本地坐标系
void Image::initLCS(std::shared_ptr<RoiRectangle>& roi)
{
    if (!roi)
    {
        LOG_NOTIFY("roi is invalid.\n");
        return;
    }

    cv::Point2f roiCenter = roi->center_.getValue();
    double      roiAngle = roi->radian_.getValue() * 180 / CV_PI;  //单位：角度

    try {
        //得到ROI对应的旋转矩形
        cv::RotatedRect rr = roi->minAreaRect();

        //旋转矩形的顶点
        cv::Point2f roiVertex[4];  //0-3：bottomLeft,topLeft,topRight,bottomRight。与ROI的角度和方向相关
        rr.points(roiVertex);
        cv::Point2f orgPt = roiVertex[1];
        this->initLCS(orgPt, roiCenter, roiAngle, true);
    }
    catch (cv::Exception& ex)
    {
        LOG_NOTIFY("cv::Exception. err={}.\n", ex.what());
    }
}


//初始化本地坐标系。取图tools使用
//org ： 原点坐标  pivot：旋转支点坐标  theta：旋转角度（度数），+顺时针，-逆时针
void Image::initLCS(cv::Point2f org, cv::Point2f pivotPt, double theta, bool root)
{
    localCS_ = std::make_shared<CCalibObjLocal>();
    if (localCS_)
        localCS_->init(org, pivotPt, theta, root);
}

//映射到老图的坐标系
void Image::remap(const cv::Point2f& src, cv::Point2f& dst)
{
    if (localCS_)
        localCS_->remap(src, dst);
    else
        dst = src;
}

//映射到新图的坐标
void Image::demap(const cv::Point2f& src, cv::Point2f& dst)
{
    if (localCS_)
        localCS_->demap(src, dst);
    else
        dst = src;
}


static QImage matToQImage_safe(cv::Mat &mat, float zoom, const QSize &maxSize, bool *isUnsupported) {
    if (isUnsupported) *isUnsupported = false;

    //LOG_INFO("mat ref = {}, {}, type = {}, data = {}", mat.u->refcount, mat.u->urefcount, mat.type(), (void *)mat.ptr());

    QSize oriSize = cv2qt(mat.size());
    QSize size = oriSize;
    if (zoom > 0 && zoom < 1)
        size = size * zoom;
    if (!maxSize.isEmpty())
        size.scale(maxSize, Qt::AspectRatioMode::KeepAspectRatio);
    // avoid single line image crash.
    if (size.width() <= 0) size.setWidth(oriSize.width());
    if (size.height() <= 0) size.setHeight(oriSize.height());

    QImage qImage;
    
#if 0
    // 增加buf，并避免被优化掉   
    // 先验证能否跑稳定，再解决QImage破坏的问题   
    volatile char buf[sizeof(QImage)*8];
    buf[0] = '\0';
    buf[sizeof(buf) - 1] = '\0';
    LOG_DEBUG("buf = {}", (int)buf[0]);
#endif
    bool reFlag = false;
    if (size.width() < oriSize.width() || size.height() < oriSize.height()) {
        PTD;
        cv::resize(mat, mat, qt2cv(size));
        reFlag = true;
    }

    if (mat.type() == CV_8UC1) {
        PTD;
        // 单通道图像，认为是8位灰度图  
        cv::Mat newMat;
        cv::cvtColor(mat, newMat, cv::COLOR_GRAY2RGB);
        mat = newMat;
        qImage = QImage(mat.data, mat.cols, mat.rows, (int)mat.step, QImage::Format_RGB888);
    }
    else if (mat.type() == CV_8UC3) {
        // 3通道图像，认为是24位BGR  
        if (!reFlag) {
            // 防止原图上绘制,拷贝一份
            cv::Mat newMat;
            newMat = mat.clone();
            mat = newMat;
        }
        qImage = QImage(mat.data, mat.cols, mat.rows, (int)mat.step, QImage::Format_BGR888);
    }
    else if (mat.type() == CV_8UC4) {
        PTD;
        // 4通道图像，认为是32位BGRA  
        cv::Mat newMat;
        cv::cvtColor(mat, newMat, cv::COLOR_BGRA2RGBA);
        mat = newMat;
        qImage = QImage(mat.data, mat.cols, mat.rows, (int)mat.step, QImage::Format_RGBA8888);
    }
    else {
        if (isUnsupported) *isUnsupported = false;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        qImage = QImage(size, QImage::Format_BGR888);
#else
        qImage = QImage(size, QImage::Format_RGB888);
#endif
    }

    PTD;
    return qImage;
}

static QImage matToQImage_normal(const cv::Mat &mat, float zoom, const QSize &maxSize, bool inMemory, bool *isUnsupported) {
    if (isUnsupported) *isUnsupported = false;

    //LOG_INFO("mat ref = {}, {}, type = {}, data = {}", mat.u->refcount, mat.u->urefcount, mat.type(), (void *)mat.ptr());

    QSize oriSize = cv2qt(mat.size());
    QSize size = oriSize;
    if (zoom > 0 && zoom < 1)
        size = size * zoom;
    if (!maxSize.isEmpty())
        size.scale(maxSize, Qt::AspectRatioMode::KeepAspectRatio);

    QImage qImage;

    if (mat.type() == CV_8UC1) {
        PTD;
        // 单通道图像，认为是8位灰度图
        qImage = QImage(mat.data, mat.cols, mat.rows, (int)mat.step, QImage::Format_Grayscale8);

        if (size != oriSize) {
            PTD;
            qImage = qImage.scaled(size, Qt::IgnoreAspectRatio, Qt::FastTransformation); // 产生一次数据复制
        }

        if (!inMemory) {
            PTD;
            qImage = qImage.convertToFormat(QImage::Format_RGB888); // 产生一次数据复制
        }
    }
    else if (mat.type() == CV_8UC3) {
        PTD;
        // 3通道图像，认为是24位BGR
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        qImage = QImage(mat.data, mat.cols, mat.rows, mat.step, QImage::Format_BGR888);

        if (size != oriSize) {
            PTD;
            qImage = qImage.scaled(size, Qt::IgnoreAspectRatio, Qt::FastTransformation); // 产生一次数据复制
        }

        if (!inMemory) {
            PTD;
            qImage = qImage.convertToFormat(QImage::Format_RGB888); // 产生一次数据复制
        }
#else
        // 3通道图像，认为是24位RGB（不对）
        qImage = QImage(mat.data, mat.cols, mat.rows, (int)mat.step, QImage::Format_RGB888);

        if (size != oriSize)
            qImage = qImage.scaled(size, Qt::IgnoreAspectRatio, Qt::FastTransformation); // 产生一次数据复制

        qImage = qImage.rgbSwapped(); // 产生一次数据复制
#endif
    }
    else if (mat.type() == CV_8UC4) {
        PTD;
        // 4通道图像，认为是32位BGRA
        // QT不支持 BGRA 格式，因此先用 RGBA读取（这显然是不对的），再强转成RGB，再强转成BGR
        qImage = QImage(mat.data, mat.cols, mat.rows, (int)mat.step, QImage::Format_RGBA8888);

        if (size != oriSize) {
            PTD;
            qImage = qImage.scaled(size, Qt::IgnoreAspectRatio, Qt::FastTransformation); // 产生一次数据复制
        }

        PTD;
        qImage = qImage.convertToFormat(QImage::Format_RGB888); // 产生一次数据复制
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        PTD;
        qImage.reinterpretAsFormat(QImage::Format_BGR888);
#else
        qImage = qImage.rgbSwapped(); // 产生一次数据复制
#endif
    }
    else {
        if (isUnsupported) *isUnsupported = false;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        qImage = QImage(size, QImage::Format_BGR888);
#else
        qImage = QImage(size, QImage::Format_RGB888);
#endif
    }

    PTD;
    return qImage;
}

QImage matToQImage(cv::Mat &mat, float zoom, const QSize &maxSize, bool *isUnsupported) {
    const auto &cheatCode = CheatCode::get();
    if (!cheatCode.matToQImage_) {
        return matToQImage_safe(mat, zoom, maxSize, isUnsupported);
    }
    else {
        return matToQImage_normal(mat, zoom, maxSize, false, isUnsupported);
    }
}

cv::Mat qImageToMat(QImage &image, bool *isUnsupported) {
    if (isUnsupported) *isUnsupported = false;

    if (image.format() == QImage::Format_RGB888) {
        // 3通道图像，认为是24位BGR
        image = image.rgbSwapped(); // 产生一次数据复制
        return cv::Mat(image.height(), image.width(), CV_8UC3, (void *)image.bits(), (size_t)image.bytesPerLine());
    }
    else if (image.format() == QImage::Format_BGR888) {
        // 3通道图像，认为是24位BGR
        return cv::Mat(image.height(), image.width(), CV_8UC3, (void *)image.bits(), (size_t)image.bytesPerLine());
    }
    else if (image.format() == QImage::Format_Grayscale8) {
        return cv::Mat(image.height(), image.width(), CV_8UC1, (void *)image.bits(), (size_t)image.bytesPerLine());
    }
    else if (image.format() == QImage::Format_RGBA8888) {
        image = image.rgbSwapped(); // 产生一次数据复制
        return cv::Mat(image.height(), image.width(), CV_8UC4, (void *)image.bits(), (size_t)image.bytesPerLine());
    }
    else {
        if (isUnsupported) *isUnsupported = true;
        return cv::Mat();
    }
}


bool Snapshot::save(const QString &fileName, const char *format, int quality) {

    if (!this->layerManager_)
        return false;

    //PTW;
    // 转换图像
    bool isUnsupported = false;
    cv::Mat mat = this->image_.get();
    QSize oriSize = cv2qt(mat.size());
    QImage drawImage = matToQImage(mat, this->zoom_, this->maxSize_, &isUnsupported);

    //PTW;
    {
        QPainter painter(&drawImage);
        painter.setClipRect(0, 0, drawImage.width(), drawImage.height());

        if (isUnsupported) {
            //this->drawUnsupported(painter, 5, 5, mat.type());
        }

        //PTW;
        this->layerManager_->initialize(&painter, oriSize);

        //PTW;
        // 绘制
        painter.setRenderHints(QPainter::Antialiasing);
        this->layerManager_->paint(painter, true);
    }

    //LOG_INFO("drawImage = {}, {}", drawImage.isNull(), drawImage.size());

    // 保存
    LOG_DEBUG("path = {}, image size = {}", fileName, drawImage.size());

    //PTW;
#if 0
    cv::Mat mat = qImageToMat(drawImage, nullptr);
    if (mat.empty()) return false;
    quality = (quality >= 0 && quality <= 100 ? quality : 95);
    if (!cv::imwrite(fileName.toLocal8Bit().data(), mat,
            { cv::IMWRITE_JPEG_QUALITY, quality }
        ))
        return false;
#else
    if (!drawImage.save(fileName, nullptr, quality))
        return false;
#endif
    //PTW;

#if 0
    // 不需要了，LayerManager已能安全析构  
    std::shared_ptr<hi_mutex> mutex(std::make_shared<hi_mutex>(LOC));;
    std::unique_lock<hi_mutex> lock(*mutex);
    {
        auto layerManager = this->layerManager_;
        this->layerManager_.reset();
        TlApplication::runInGuiThread([layerManager, mutex]() mutable {
            std::unique_lock<hi_mutex> lock(*mutex);
            layerManager.reset();
        }, false);
    }
#endif

    //PTW;
    return true;
}
