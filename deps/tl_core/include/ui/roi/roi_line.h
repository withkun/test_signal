#ifndef INC_ROI_LINE_H_
#define INC_ROI_LINE_H_
#pragma once

#include "../roi.h"
#include <QCursor>
#include <QPointF>

struct EXPORTED RoiLine : public Roi {
    RoiLine();
    RoiLine(const RoiLine &right);

    cv::RotatedRect minAreaRect() const override; // 获取最小外接矩形

    // 获取roi区域的图像(超出图像范围的部分, 使用patchBgra填充)
    // tryInPlace: true 输出图像尽量在原图上构建; false 不影响原图
    // isMarginTransparent: roi区域外的设置为透明区域
    // 返回值: 裁剪后的图像和实际旋转区域
    std::pair<cv::Mat, cv::RotatedRect> roiImage(const cv::Mat &inputImage, const cv::Scalar &patchBgra, bool tryInPlace, bool isMarginTransparent) const override;

    // 获取姿态
    Attitude getAttitude() const override;
    // 获取中心
    cv::Point2f getCenter() const override;

    bool contains(const cv::Point2f &point) const override; // 判断点是否在Roi区域之内

    // 从绑定的姿态位置的区域(从this Roi对象), 转成相对于图像的区域
    std::shared_ptr<Roi> attitudeToImage(const Attitude *attitude) const override;
    // 从相对于图像的区域, 转到绑定的姿态位置的区域
    std::shared_ptr<Roi> imageToAttitude(const Attitude *attitude) const override;
    // 解绑姿态变量(从相对于姿态的坐标, 转成图像坐标)
    void detachAttitude(const Attitude *attitude) override;
    // 绑定姿态变量(从图像坐标, 转成相对于姿态的坐标)
    void attachAttitude(const Attitude *attitude) override;

    void paint(UiRoi &uiRoi, QPainter &qp, bool isFirstInGroup, bool isDrawHotSpot)override;

    // 具体Roi对象比较
    bool equals(const Roi& other) const override;

    DataProperty<cv::Point2f> start_;  // 起点
    DataProperty<cv::Point2f> end_;    // 终点
};

struct UiRoiLine : public UiRoi {
    Q_OBJECT
public:
    UiRoiLine(const std::shared_ptr<Roi> &roi);
    ~UiRoiLine() override;

    bool isOnObject(const QPointF &pos, Qt::CursorShape &mouseDirection) override;
    void paint(QPainter &qp, bool isDrawHotSpot) override;

    // 运行状态机
    void runInitialize() override;      // 初始状态, 自由绘制
    void runEdit() override;            // 绘制完可编辑状态

    void runMove(const QPointF &startPos);  // 移动状态
    void runResize(DataProperty<cv::Point2f> &resizePoint);
    void runContextMenu(const QPointF &mousePos, const std::function<void(QMenu *, const FnAddMenu &)> &onMenuCreated) override; // 右键菜单

private:
    bool handleInitEvents(QEvent *event) override;   // 创建阶段事件分发
    bool handleEditEvents(QEvent *event) override;   // 编辑阶段事件分发

    // ---- 兜底函数 ----
    void cancelInit();                  // 创建失败兜底(非左键取消 → remove)
    void finishInit();                  // 创建成功兜底(trigger kInit → runEdit)

    // ---- 移动 ----
    bool handleMoveEvent(QEvent *event);
    bool handleResizeEvent(QEvent *event);

    // ---- 状态枚举 ----
    enum class LineState {
        Idle,
        WaitForStartPoint,   // 初始化: 等待点击起点
        WaitForEndPoint,     // 初始化: 点击起点后等待点击终点(点击模式)
        Dragging,            // 初始化: 拖拽终点中
        DraggingMove,        // 编辑: 整体平移
        DraggingResize,      // 编辑: 端点拉伸
        EditingText          // 编辑: 文字编辑
    };
    LineState m_state = LineState::Idle;

private:
    friend struct EXPORTED RoiLine;
    class Impl;
    std::unique_ptr<Impl> impl_;
};
#endif