#pragma once
#ifndef INC_IMAGE_CONTROLLER_H_
#define INC_IMAGE_CONTROLLER_H_

#include "utils/lib_export.h"
#include "types/image.h"
#include "types/task.h"
#include "types/flow.h"
#include "roi.h"
#include "osd.h"
#include <QPixmap>
#include <QWidget>
#include <QPainterPath>
#include <QPaintEvent>
#include <QFocusEvent>
#include <QResizeEvent>
#include <QWheelEvent>

namespace Ui {
class ImageController;
}

struct EXPORTED ColorCache;
class EXPORTED LayerManager;

class EXPORTED ImageController : public QWidget
{
    Q_OBJECT

public:
    explicit ImageController(QWidget *parent = nullptr);
    virtual ~ImageController();

    // 初始使能显示功能
    void setFeatures(int features);
    // 设定是否只读
    void setReadOnly(bool isReadOnly);

    // 新建Roi区域
    std::shared_ptr<UiRoi> newRoi(const RoiFactory &roiFactory, const std::string &layerName);
    // 加载现有的Roi区域
    std::shared_ptr<UiRoi> loadRoi(const std::shared_ptr<Roi > &roi, const std::string &layerName);

    // 绑定图像变量
    void bindOutputImage(DataProperty<std::string> &selectVar,                                  // 图像变量
                         bool checkAllTask,                                                     // 是否绑定所有任务的变量？
                         const std::function<void(VariantEnum &)> &makeCustomVariable = nullptr // 对匹配的变量集合做用户定制
    );

    // 绑定可选显示变量
    void bindSelectedVars(VStrSet &selectedVars /* 可选显示变量 */);

    // 绑定（聚合的）roi区域是否可修改
    void bindRoiMutable(DataProperty<bool> &roiMutable);

    // 绑定（聚合的）是否显示OSD标签  
    void bindOsdLabelVisible(DataProperty<bool> &isOsdLabelVisible);

    // 绑定Roi对象区域
    void bindRois(VList<std::shared_ptr<Roi>> &roisToShow, // 显示的roi数组定义
                  VList<std::shared_ptr<Roi>> &roisToSave, // 编辑改动时保存的roi数组定义
                  const std::string &layerName,
                  bool isRefRoi);
    // 保存Roi对象区域
    VList<std::shared_ptr<Roi>> saveRois(const std::string &layerName) const;

    // 绑定引用的Roi对象定义
    void bindRefRoiVars(VStrSet &refRoiVars /* 引用位置定义 */);
    // 保存引用的Roi对象区域
    //VList<std::shared_ptr<Roi>> saveRefRois() const;

    // 绑定Osd对象区域（map key参数为layerName）
    void bindOsds(VMap<std::shared_ptr<Osd>> &osds); // osd位置定义
    // 绑定Osd对象区域（旧办法，需要指定层）
    void bindOsds(VList<std::shared_ptr<Osd>> &osds, // osd位置定义
                  const std::string &layerName);
    // 保存Osd对象区域
    //VList<std::shared_ptr<Osd>> saveOsds(const std::string &layerName) const;

    // 将流程参数附着到本图像视图
    void setFlow(const std::shared_ptr<Flow> &flow);
    // 将任务参数附着到本图像视图  
    void setTask(const std::shared_ptr<Task> &task);
    // 获取附着的将流程参数   
    std::shared_ptr<Flow> getFlow() const;
    // 获取附着的将任务参数   
    std::shared_ptr<Task> getTask() const;
    // 获取附着的将widget参数   
    std::shared_ptr<Widget> getWidget() const;
    // 设置（或更新）显示的图片
    void setImage(const std::string &imageVarName);
    // 设置（或更新）显示的图片
    void setImage(const std::shared_ptr<Image> &image);
    // 获取当前显示的图片
    std::shared_ptr<Image> getImage() const;

    // 获取第一个任务名作为窗体名
    QString getName();

    // 显示/或隐藏“加载中”动图
    void showLoading(bool isShow);

    // 设置颜色值缓存器  
    void setColorCache(const std::shared_ptr<ColorCache> &colorCache);
    // 设置颜色值缓存器（已废弃，保持API兼容）  
    void setColorCache(const std::shared_ptr<ColorCache> *colorCache);

    // 保存显示图片（isExactAsWindow: true, 窗口原样显示; isExactAsWindow, 调整到图片范围显示）
    QImage saveToPixmap(bool isExactAsWindow, float zoom, const QSize &maxSize);
    // 快速版的保存办法（不画图，只保存数据）
    Snapshot saveToSnapshot(float zoom = 1, const QSize &maxSize = QSize());

    // 获取层管理器
    std::shared_ptr<LayerManager> getLayerManager();
    // 更新层菜单
    void updateLayerMenu();

    // 图片控件（去除各种操作buttons）的显示区域及其相对于ImageController的起始位置
    QRect imageViewerRect() const;
    QPoint imageViewerRectPos0() const;
    //将source 控件中的点pos的坐标，反向映射到imageViewer的局部坐标
    QPoint imageViewerPosFrom(const QWidget* source, const QPoint& pos) const;
    //将imageViewer的点pos的局部坐标,映射到 dest 控件中的坐标位置
    QPoint imageViewerPosTo(const QWidget* dest, const QPoint& pos) const;
    QPointF imageViewerPosFrom(const QWidget* source, const QPointF& pos) const;
    QPointF imageViewerPosTo(const QWidget* dest, const QPointF& pos) const;
    

    // 图片缩放后实际显示区域（图像坐标）  
    QRectF zoomRect() const;
    // 设置图片缩放后实际显示区域（图像坐标）  
    virtual void setZoomRect(const QRectF &rect);
    // 图片缩放中心（图像坐标）  
    QPointF zoomCenter() const;
    // 设置图片缩放中心（图像坐标）  
    void setZoomCenter(const QPointF &point);

    // 评估避开主图区的位置  
    QPoint getAvoidanceZone(QWidget *widget) const;

    // 选择显示窗口  
    void selectViewers(bool selectPclViewer, bool selectImageViewer);

    // 显示网格线  
    void setCrossLines(int lineCount);
    // 获取网格线数量  
    int crossLine() const;

    // 获取不显示层
    VStrSet hiddenLayers() const;
    void setZoomMinValue(double zoomMinValue);

    DataProperty<double>      zoom_;            // 放大倍数
    DataProperty<cv::Point2f> zoomCenter_;      // 放大区域中心在整体图像的位置（比例 0 - 1）
    DataProperty<QSizeF>      imageSize_;       // 图像原始分辨率

protected:
    void paintEvent(QPaintEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

    void showEvent(QShowEvent *);
    void hideEvent(QHideEvent *);
    void closeEvent(QCloseEvent *);

signals:
    // 设定图片
    void taskSelected(const std::shared_ptr<Task> &task);
    // 设置（或更新）显示的图片
    void imageUpdated(const std::shared_ptr<Image> &image);
    // 层工具取得焦点
    void focusIn(UiLayerTool *layerTool);
    // 移动层工具  
    void moveLayer(UiLayerTool *layerTool);
    // 即将销毁
    void aboutToDestroy();
    // 鼠标在图像上悬停/移动时的位置显示函数（默认在状态栏显示）  
    void imageHover(const QPointF &pos, bool isOn);

private slots:
    void on_refreshButton_clicked();
    void on_zoomInButton_clicked();
    void on_zoomOutButton_clicked();
    void on_selectButton_clicked();
    void on_fullButton_clicked();
    void on_zoomSameButton_clicked();
    void on_saveButton_clicked(bool isSaveImageWithRoiOsd);
    void on_closeButton_clicked();
    void on_hideToolbar_clicked();
    void on_showToolbar_clicked();

private:
    // 根据图像和显示区域大小，更新缩放系数

    Ui::ImageController   *ui;
    class Impl;
    std::unique_ptr<Impl> impl_;
};

#endif // INC_IMAGE_CONTROLLER_H_
