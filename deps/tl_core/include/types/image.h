#pragma once
#ifndef INC_IMAGE_H_
#define INC_IMAGE_H_

#include <memory>
#include <vector>
#include <string>
#include <chrono>
#include "nlohmann/json.hpp"
#include "utils/lib_export.h"
#include "utils/data_bind.h"
#include "utils/misc.h"
#include "utils/hi_safe_ptr.h"
#include "calib/calibObj.h"
#include "calib/calibObjLocal.h"
#include "types/pcl.h"

// 图像数据
#ifdef HAVE_OPENCV
#include <opencv2/opencv.hpp>
//using Image = cv::Mat;

#else
#   error "Please set TlLib_Dir_OpenCV to the opencv install directory"
#endif

// 包含抓取信息的图像（抓取时刻、相机名、位置等）
struct EXPORTED RoiRectangle;
class EXPORTED CameraDevice;
class EXPORTED LayerManager;


//拍照信息
using stPhotoInfo = struct  _stPhotoInfo_ {
    TimePoint                              time_;      // 抓图的时刻

    std::weak_ptr<CameraDevice>            camera_;    // 抓图所用的相机
    size_t                                 index_;     // 抓图的相机索引
    uint                                   frameNo_;   //帧号
    std::string                            position_;  // 抓图的机台位置
    int                                    exposure_;  // 曝光时间。单位微秒
    int                                    gain_;      // 增益值
    std::string                            devName_;
    std::string                            camIP_;      //相机IP xx.xx.xx.xx
    std::string                            camSN_;      //相机系列号

    _stPhotoInfo_() :
        time_()
        , index_(1)
        , frameNo_(1)
        , position_("0")
        , exposure_(0)
        , gain_(0)
        , devName_("")
        , camIP_("0.0.0.0")
        , camSN_("0")
    {
    }

    bool operator==(const _stPhotoInfo_& right) const {
        return this->time_ == right.time_
            && this->camera_ == right.camera_
            && this->index_ == right.index_
            && this->frameNo_ == right.frameNo_
            && this->position_ == right.position_
            && this->exposure_ == right.exposure_
            && this->gain_ == right.gain_
            && this->devName_ == right.devName_
            && this->camIP_ == right.camIP_
            && this->camSN_ == right.camSN_
            ;
    }
};

class EXPORTED Image
    : public std::enable_shared_from_this<Image>
    , public BindingData {
public:
    Image();
    Image(cv::Point2f org, cv::Point2f pivotPt, double angle);
    Image(std::shared_ptr<RoiRectangle>& roi);
    Image(const Image &image);
    Image(const std::shared_ptr<Image> &ptr_image);
    Image(const cv::Mat &image,const stPhotoInfo &photoInfo, std::shared_ptr<CCalibObj> calibObj);
    ~Image();

    void photoInfo(const stPhotoInfo& photoInfo); //设置拍照信息
    stPhotoInfo photoInfo() { return photoInfo_; }; //返回拍照信息

    stPhotoInfo                            photoInfo_;  //拍照信息
    hi_safe<cv::Mat>                       image_;      // 图像
    std::shared_ptr<CCalibObj>             calibObj_;   // 绑定的标定对象。缺省为default

    hi_safe<std::shared_ptr<TlPointCloud>> pointCloud_; // 点云数据

    inline size_t width() const { return image_.get().cols; }
    inline size_t height() const { return image_.get().rows; }
    inline QSize imageSize() const { return {image_.get().cols, image_.get().rows}; }
    inline bool empty() const { return image_.get().empty(); }
    bool operator==(const Image &right) const;

    inline std::shared_ptr<CCalibObj> getCalibObj() const { return calibObj_;}
    inline void setCalibObj(std::shared_ptr<CCalibObj> calibObj)  { calibObj_ = calibObj; }
    inline std::string getDevName() const { return photoInfo_.devName_; }
    inline void setDevName(std::string devName) { photoInfo_.devName_ = devName; }

    std::shared_ptr<Image> roiGrabCut(std::shared_ptr<RoiRectangle>& roi);  //根据roi抠图，生成一个新的image对象，同时生成一个本地坐标系
    void initLCS(cv::Point2f org, cv::Point2f pivotPt, double angle, bool root = true); //初始化本地坐标系。取图tools使用
    void initLCS(std::shared_ptr<RoiRectangle>& roi); //根据roi生成本地坐标系
    void remap(const cv::Point2f& src, cv::Point2f& dst);  //映射到老图的坐标系
    void demap(const cv::Point2f& src, cv::Point2f& dst);  //映射到新图的坐标
private:
    std::shared_ptr<CCalibObjLocal>             localCS_;
    std::shared_ptr<CCalibObjLocal> getLCS() { return localCS_; }
};


// 图片快照
class EXPORTED Snapshot
    : public std::enable_shared_from_this<Snapshot> {
public:
    hi_safe<cv::Mat>    image_;
    float               zoom_{1.};
    QSize               maxSize_;
    std::shared_ptr<LayerManager> layerManager_;
    bool save(const QString &fileName, const char *format = nullptr, int quality = -1);
};

// 转成json对象
EXPORTED nlohmann::json saveImageToJson(const Image &image);

// 读取图像
EXPORTED cv::Mat imageRead(const std::string &path, int flags = cv::IMREAD_COLOR);

// 支持fmt或iostream输出
EXPORTED std::ostream &operator <<(std::ostream &out, const Image &val);

// cv::Mat转为QImage；mat可能被修改（指向新的cv::Mat，不是改其数据），以适应QImage
EXPORTED QImage matToQImage(cv::Mat &mat, float zoom, const QSize &maxSize, bool *isUnsupported);
// QImage转为cv::Mat
EXPORTED cv::Mat qImageToMat(QImage &image, bool *isUnsupported);

#endif
