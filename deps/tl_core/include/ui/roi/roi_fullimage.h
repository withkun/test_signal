#pragma once
#ifndef INC_ROI_FULLIMAGE_H_
#define INC_ROI_FULLIMAGE_H_

#include "../roi.h"
#include <QCursor>
#include <QPointF>

#define ZOOM_MIN_PIXEL 5
#define ZOOM_MIN_VALUE 0.5
#define ZOOM_STEP      1.1

// 矩形 ROI 区域定义
struct EXPORTED RoiFullImage : public Roi {
    RoiFullImage();
    RoiFullImage(const RoiFullImage &right);

    cv::RotatedRect minAreaRect() const override; // 获取最小外接矩形

    // 获取roi区域的图像(超出图像范围的部分, 使用patchBgra填充)
    // tryInPlace: true 输出图像尽量在原图上构建; false 不影响原图
    // isMarginTransparent: roi区域外的设置为透明区域
    // 返回值: 裁剪后的图像和实际旋转区域
    std::pair<cv::Mat, cv::RotatedRect> roiImage(const cv::Mat &inputImage, const cv::Scalar &patchBgra, bool tryInPlace, bool isMarginTransparent) const override;

    // 获取姿态
    Attitude getAttitude() const override;

    bool contains(const cv::Point2f &point) const override; // 判断点是否在Roi区域之内

    void paint(UiRoi &uiRoi, QPainter &qp, bool isFirstInGroup, bool isDrawHotSpot) override;

    // 具体Roi对象比较
    bool equals(const Roi& other) const override;

    DataProperty<double>  zoom_;          // 放大倍数
    DataProperty<cv::Point2f> zoomCenter_;// 放大区域中心在整体图像的位置(比例 0 - 1)
};

// 处理整个图像拖动, 缩放等事件, 并不需要圈出一个区域
struct EXPORTED UiRoiFullImage : public UiRoi {
    Q_OBJECT
public:
    UiRoiFullImage(const std::shared_ptr<Roi> &roi);
    ~UiRoiFullImage() override;

    void initialize();
    void paint(QPainter &qp, bool isDrawHotSpot) override;

    // ============================================================
    // 事件处理入口
    // 全图 ROI 的事件处理与具体 ROI 不同: 不参与基类按 m_mode 的
    // Initializing/Editing 分发, 而是覆写 handleEvent 按自身状态分发.
    // 因此两个标准 handler 固定返回 false(保留重写以符合接口规范).
    // ============================================================
    bool handleEvent(QEvent *event) override;

    void runMove();                                 // 移动状态
    void runSelectImageArea();                      // 框选缩放: 等待起点

    // 调整中心点以避免缩放或移动出界
    static QPointF adjustZoomCenter(const QPointF &center, double zoom);

private:
    bool isOnObject(const QPointF &pos, Qt::CursorShape &mouseDirection) override;
    void runInitialize() override;                  // 无初始场景
    void runEdit() override;                        // 无编辑场景

    void runMoving(const QPointF &startPos);        // 视图平移: 起点取 dragStartWidgetPos_
    void runSelectingImageArea(const QPointF &startPos);    // 框选缩放: 拖拽中起点取 impl_->selectStart_

    // 框选结束时把选框换算为 zoom_ / zoomCenter_(对应原 then 中的计算)
    void applySelectZoomArea();

    QPointF oldWidgetToImage(const QPointF &pos) const;

    bool handleMoveEvents(QEvent *event);           // bool handleEventIdle(QEvent *event);
    bool handleDraggingEvents(QEvent *event);       // bool handleEventDraggingMove(QEvent *event);
    bool handleSelectImageArea(QEvent *event);      // bool handleEventWaitForBoxStart(QEvent *event);
    bool handleSelectingImageArea(QEvent *event);   // bool handleEventDraggingBox(QEvent *event);

    // 全图 ROI 状态: 与具体 ROI 的 Initializing/Editing 两态无关, 独立维护
    enum class FullImageState {
        Idle,             // 主循环(悬停设光标 / 左键平移 / 右键菜单)
        DraggingMove,     // 视图平移中
        WaitForBoxStart,  // 框选缩放: 等待起点
        DraggingBox,      // 框选缩放: 拖拽中
    };
    FullImageState m_state = FullImageState::Idle;

    friend struct EXPORTED RoiFullImage;
    class Impl;
    std::unique_ptr<Impl> impl_;
};
#endif