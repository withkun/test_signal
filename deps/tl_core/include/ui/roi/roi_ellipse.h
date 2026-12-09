#pragma once
#ifndef INC_ROI_ELLIPSE_H_
#define INC_ROI_ELLIPSE_H_

#include "../roi.h"


struct EXPORTED RoiEllipse : public Roi {
    RoiEllipse();
    RoiEllipse(const RoiEllipse &right);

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

    void paint(UiRoi &uiRoi, QPainter &qp, bool isFirstInGroup, bool isDrawHotSpot) override;

    // 具体Roi对象比较
    bool equals(const Roi& other) const override;

    DataProperty<double>      radian_;  // 旋转角度
    DataProperty<cv::Point2f> center_;  // 中心位置(相对于父窗口的位置. 组件旋转中心, 不计算拖拉组件)
    DataProperty<double>      xRadius_; // 椭圆标准方程 (x/xr)^2 + (y/yr)^2 = 1
    DataProperty<double>      yRadius_; // 椭圆标准方程 (x/xr)^2 + (y/yr)^2 = 1
};

struct UiRoiEllipse : public UiRoi {
    Q_OBJECT
public:
    UiRoiEllipse(const std::shared_ptr<Roi> &roi);
    ~UiRoiEllipse() override;

    bool isOnObject(const QPointF &pos, Qt::CursorShape &mouseDirection) override;
    void paint(QPainter &qp, bool isDrawHotSpot) override;

    void runInitialize() override;          // 初始状态, 自由绘制
    void runEdit() override;                // 绘制完可编辑状态

    void runMove();                         // 移动状态
    void runRotate();                       // 旋转状态
    void runResize(const Qt::CursorShape &mouseDirection); // 尺寸拉伸状态
    void runContextMenu(const QPointF &mousePos, const std::function<void(QMenu *, const FnAddMenu &)> &onMenuCreated) override; // 右键菜单

private:
    bool handleInitEvents(QEvent *event) override;  // 创建阶段事件分发
    bool handleEditEvents(QEvent *event) override;  // 编辑阶段事件分发

    void cancelInit() override;                     // 创建取消兜底(非左键/中断): 释放资源, 移除 ROI
    void finishInit();                              // 创建成功兜底: 释放鼠标, 清焦点, 触发kInit, 转入编辑态

    bool handleMoveEvent(QEvent *event);
    bool handleRotateEvent(QEvent *event);
    bool handleResizeEvent(QEvent *event);

    enum class EllipseState {
        Idle,
        WaitForCorner,     // 初始化: 等待左键落第一点(圆心预览跟随)
        DraggingCorner,    // 初始化: 对角拖拽确定长/短轴
        DraggingMove,      // 编辑: 移动中心
        DraggingRotate,    // 编辑: 旋转
        DraggingResize,    // 编辑: 拉伸长/短轴
    };
    EllipseState     m_state = EllipseState::Idle;

private:
    friend struct EXPORTED RoiEllipse;
    class Impl;
    std::unique_ptr<Impl> impl_;
};
#endif