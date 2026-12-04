#pragma once
#ifndef INC_ROI_FREEDRAW_H_
#define INC_ROI_FREEDRAW_H_

#include "../roi.h"
#include <QPointF>

struct EXPORTED RoiFreeDraw : public Roi {
    // roiType: polygon  封闭连接线
    //          polyline 非封闭连接线
    RoiFreeDraw(const std::string &roiType);
    RoiFreeDraw(const RoiFreeDraw &right);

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
    void paint(UiRoi &uiRoi, QPainter &qp, bool isFirstInGroup, bool isDrawHotSpot, const std::shared_ptr<QPointF> &movingPoint);

    // 具体Roi对象比较
    bool equals(const Roi& other) const override;

    VList<cv::Point2f>        points_; // 所有顶点
};

struct UiRoiFreeDraw : public UiRoi {
    Q_OBJECT
public:
    UiRoiFreeDraw(const std::string &roiType, const std::shared_ptr<Roi> &roi);
    ~UiRoiFreeDraw() override;

    bool isOnObject(const QPointF &pos, Qt::CursorShape &mouseDirection) override;
    void paint(QPainter &qp, bool isDrawHotSpot) override;

    // ---------- 初始化阶段 ----------
    void runInitialize() override;                                 // 初始状态, 自由绘制
    bool handleInitEvents(QEvent *event) override;                 // 事件处理: 按 m_state 分发
    void cancelInit();                                             // 创建失败兜底
    void finishInit();                                             // 创建成功兜底

    // ---------- 编辑阶段 ----------
    void runEdit() override;                                       // 绘制完可编辑状态
    bool handleEditEvents(QEvent *event) override;                 // 事件处理: 按 m_state 分发

    // ---------- 移动(含整体平移 / 质心旋转, 由 moveType_ 切换)----------
    void runMove(const QPointF &mousePos);                         // 状态初始化
    bool handleMove(QEvent *event);                                // 事件处理

    // ---------- 单顶点拉伸 ----------
    void runResize(const QPointF &mousePos, size_t cornerIndex);   // 状态初始化
    bool handleResize(QEvent *event);                              // 事件处理

    void runCornerContextMenu(const QPointF &mousePos, size_t cornerIndex);  // 点击连接点时的弹出菜单处理
    void runBorderContextMenu(const QPointF &mousePos, size_t startIndex, size_t endIndex); // 点击边框的弹出菜单处理

    // 数据get/set
    void setPoint(size_t offset, const QPointF &point);
    void insertPoint(size_t offset, const QPointF &point);
    void erasePoint(size_t offset);
    void clearPoints();

    // 状态枚举(switch 分发依据)
    enum class FreeDrawState {
        Idle,                // 编辑空闲态: 悬停光标, 命中分派
        WaitForFirstPoint,   // 初始化第一阶段: 等待首点(左键开始, 非左键取消)
        AddingPoints,        // 初始化第二阶段: 逐点添加, movingPoint 跟随预览
        DraggingMove,        // runMove: 整体平移或质心旋转
        DraggingResize,      // runResize: 拖拽单个顶点
        EditingText,         // runModifyText: 编辑标签文字
    };
    FreeDrawState m_state = FreeDrawState::Idle;

private:
    friend struct EXPORTED RoiFreeDraw;
    class Impl;
    std::unique_ptr<Impl> impl_;
};

#endif