#pragma once
#ifndef INC_ROI_LABEL_AREA_H_
#define INC_ROI_LABEL_AREA_H_

#include "../roi.h"
#include <QCursor>
#include <QPointF>

// 矩形 ROI 区域定义
struct EXPORTED RoiLabelArea : public Roi {
    RoiLabelArea();
    RoiLabelArea(const RoiLabelArea &right);

    cv::RotatedRect minAreaRect() const override; // 获取最小外接矩形

    // 获取roi区域的图像(超出图像范围的部分, 使用patchBgra填充)
    // tryInPlace: true 输出图像尽量在原图上构建; false 不影响原图
    // isMarginTransparent: roi区域外的设置为透明区域
    // 返回值: 裁剪后的图像和实际旋转区域
    std::pair<cv::Mat, cv::RotatedRect> roiImage(const cv::Mat &inputImage, const cv::Scalar &patchBgra, bool tryInPlace, bool isMarginTransparent) const override;

    // 获取姿态
    Attitude getAttitude() const override;

    bool contains(const cv::Point2f &point) const override; // 判断点是否在Roi区域之内

    // 从绑定的姿态位置的区域(从this Roi对象), 转成相对于图像的区域
    std::shared_ptr<Roi> attitudeToImage(const Attitude *attitude) const override;
    // 从相对于图像的区域, 转到绑定的姿态位置的区域
    std::shared_ptr<Roi> imageToAttitude(const Attitude *attitude) const override;
    // 解绑姿态变量(从相对于姿态的坐标, 转成图像坐标)
    void detachAttitude(const Attitude *attitude) override;
    // 绑定姿态变量(从图像坐标, 转成相对于姿态的坐标)
    void attachAttitude(const Attitude *attitude) override;

    virtual void paint(UiRoi &uiRoi, QPainter &qp, bool isFirstInGroup, bool isDrawHotSpot) override;

    // 具体Roi对象比较
    bool equals(const Roi& other) const override;

    DataProperty<double>      radian_;   // 旋转角度(弧度)
    DataProperty<cv::Point2f> center_;   // 中心位置(相对于父窗口的位置. 组件旋转中心, 不计算拖拉组件)
    DataProperty<cv::Size2f>  size_;     // 区域大小
};

struct UiRoiLabelArea : public UiRoi {
    Q_OBJECT
public:
    UiRoiLabelArea(const std::shared_ptr<Roi> &roi);
    ~UiRoiLabelArea() override;

    bool isOnObject(const QPointF &pos, Qt::CursorShape &mouseDirection) override;
    void paint(QPainter &qp, bool isDrawHotSpot) override;

    // 运行状态机
    void runInitialize() override;          // 初始状态, 自由绘制
    void runEdit() override;                // 绘制完可编辑状态

    void runMove();                         // 移动状态
    void runRotate();                       // 旋转状态
    void runResize(Qt::WindowFrameSection edge, const Qt::CursorShape &mouseDirection); // 尺寸拉伸状态
    void runContextMenu(const QPointF &mousePos, const std::function<void(QMenu *, const FnAddMenu &)> &onMenuCreated) override; // 右键菜单

private:
    // ---- 事件处理接口(handle 开头, 在 switch(m_state) 中被分发) ----
    bool handleInitEvents(QEvent *event) override;
    bool handleEditEvents(QEvent *event) override;

    // ---- 创建成功/失败兜底函数 ----
    void cancelInit();          // 创建失败: remove ROI
    void finishInit();          // 创建成功: trigger kInit → runEdit

    bool handleMoveEvent(QEvent *event);
    bool handleRotateEvent(QEvent *event);
    bool handleResizeEvent(QEvent *event);

    // ---- 状态枚举 ----
    enum class LabelAreaState {
        Idle,                // 编辑态: 等待点击分派
        WaitForFirstPoint,   // 初始化阶段1: 跟随鼠标预览圆心
        DraggingCorner,      // 初始化阶段2: 对角拖拽定大小
        DraggingMove,        // 移动中心
        DraggingRotate,      // 旋转
        DraggingResize,      // 边框/顶点拉伸
        EditingText          // 修改标签文本
    };
    LabelAreaState m_state = LabelAreaState::Idle;

private:
    friend EXPORTED RoiLabelArea;
    class Impl;
    std::unique_ptr<Impl> impl_;
};
#endif