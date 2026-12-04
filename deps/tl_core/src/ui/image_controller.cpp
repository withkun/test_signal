#include "ui/image_controller.h"
#include "ui_image_controller.h"
#include "ui_var_selector_toolbar.h"
#include "ui_zoom_toolbar.h"
#include "ui_roi_toolbar.h"
#include "ui_label_toolbar.h"
#include "types/task.h"
#include "types/widget.h"
#include "types/project.h"
#include "utils/var_type.h"
#include "utils/log.h"
#include "utils/event_holder.h"
#include "utils/qt_utils.h"
#include "utils/misc.h"
#include "ui/layer_manager.h"
#include "ui/roi/roi_fullimage.h"
#include "ui/osd.h"
#include "ui/tl_application.h"
#include "ui/image_info_widget.h"
#include "ui/pcl_viewer.h"
#include "promise-cpp/add_ons/qt/promise_qt.hpp"

#include <QPainter>
#include <QVBoxLayout>
#include <QSizeGrip>
#include <QMenu>
#include <QIcon>
#include <QPixmap>
#include <QMovie>
#include <QMessageBox>
#include <QFileDialog>

#undef LOADING_USE_MOVIE


#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
#define Qt_MiddleButton Qt::MiddleButton
inline Qt::Orientation wheelEventOrientation(QWheelEvent *we) {
    if (std::abs(we->angleDelta().x()) < std::abs(we->angleDelta().y()))
        return Qt::Vertical;
    else
        return Qt::Horizontal;
}
inline int wheelEventDelta(QWheelEvent *we) {
    if (wheelEventOrientation(we) == Qt::Vertical)
        return we->angleDelta().y();
    else
        return we->angleDelta().x();
}
inline QPoint wheelEventPos(QWheelEvent *we) {
    return we->position().toPoint();
}
#else
#define Qt_MiddleButton Qt::MidButton
inline Qt::Orientation wheelEventOrientation(QWheelEvent *we) {
    return we->orientation();
}
inline int wheelEventDelta(QWheelEvent *we) {
    return we->delta();
}
inline QPoint wheelEventPos(QWheelEvent *we) {
    return we->pos();
}

#endif




class ImageController::Impl {
public:
    Impl(ImageController *thiz)
        : thiz_(thiz) {
        fZoomMinValue_ = ZOOM_MIN_VALUE;
    }

    ImageController *thiz_;
    enum RenderMode {
        kRenderByUi,
        kRenderAsGrabWindow,
        kRenderAsGrabImage
    };
    RenderMode             renderMode_;     //图像渲染，是否处于抓图模式
    QSize                  grabSize_;       //抓图模式时，抓取的图像大小

    int                    features_;       //功能使能（enum Features 的组合）
    std::weak_ptr<Image>   image_;          //显示的图像
    std::string            imageVarName_;   //显示的图像关联的变量
    DataProperty<int>      showCrossLine_;  //显示交叉线条数
    double                 fZoomMinValue_;

    std::shared_ptr<LayerManager> layerManager_; //roi区域列表
    std::shared_ptr<UiRoiFullImage> roiFullImage_; //全图区域

    // 附着的流程参数
    std::weak_ptr<Flow> flow_;
    // 附着的任务参数
    std::weak_ptr<Task> task_;

    // roi状态过滤
    EventHolder roiButtonsFilter_;

    // 任务状态调整的回调函数
    EventHolder taskStatusChangedCallbacks_;

    // 固定命名层（目前为roi和默认osd）改变的事件回调
    // ( map<roi层名, 回调任务指针> ）
    struct LayerEvent {
        boost::any layerTools_;
        EventHolder layerEvent_;
        EventHolder subElementEvent_;
    };
    std::map<std::string, std::shared_ptr<LayerEvent>> layerChangedCallbacks_;

    // 姿态调整的回调函数
    VList<std::shared_ptr<Roi>> newRois_;

    EventHolder roisChangedCallbacks_;

    // 多层osd改变的事件回调, VMap<std::shared_ptr<Osd>>
    EventHolder osdsChangedCallbacks_;
    // 多层osd对象
    VMap<std::weak_ptr<UiOsd>> osdsEx_;
    // 更新osd对象
    void updateOsds(const VMap<std::shared_ptr<Osd>> &osds, std::shared_ptr<LayerManager> layerManager, bool enterEditModeForNewLayer);

    // 引用的变量改变的事件回调（map<层名，connect指针>）
    EventHolder refRoisChangedCallbacks_;
    // 引用的变量
    //VStrSet                               refRoiVars_;
    // 引用的变量所对应的窗口元素
    std::list<std::weak_ptr<UiLayerTool>> refRoiLayerTools_;
    // 更新引用的变量
    //void updateRefRois();

    // 更新变量自动osd
    void updateVarOsds(std::shared_ptr<LayerManager> layerManager, bool enterEditModeForNewLayer);

    // 显示的图片
    EventHolder outputImageBindingCallbacks_;       // 绑定的变量被修改（bindOutputImage selectVar）
    EventHolder inputImageChangedCallbacks_;        // 选择的变量被修改（task->widget_->selectInputImage_）
    EventHolder outputImageVarChangedCallbacks_;    // 图片变量被修改
    EventHolder outputImageChangedCallbacks_;       // 图片内容被修改（impl_->image_)
    // 显示的图片变量
    DataProperty<std::string> outputImage_;
    void changedSelectedImage();
    std::shared_ptr<Image> getImageByVarName();     // 根据imageVarName_更新图像


    // 选中的变量改变的事件回调（map<层名，connect指针>）
    EventHolder selectedVarsChangedCallbacks_;

    //struct SubElementEvent {
    //    hi_mutex mutex_{ LOC };
    //    EventHolder eventHolder_;
    //};
    //std::shared_ptr<SubElementEvent> selectedVarsSubElementEvent_;
    struct SubElementEvent {
        std::map<std::weak_ptr<Roi>, std::weak_ptr<BindingDataListener>> listeners_;
        ~SubElementEvent() {
            clear();
        }

        void clear() {
            for (const auto &listener : listeners_)
                BindingData::removeEventListener(listener.second);
            listeners_.clear();
        }
    };
    SubElementEvent selectedVarsSubElementEvent_;

    // 选中的变量
    VStrSet     selectedVars_;

    // roi是否可以修改标志
    EventHolder        roiMutableChangedCallbacks_;
    DataProperty<bool> roiMutable_;

    // 是否显示OSD标签
    EventHolder        osdLabelVisibleChangedCallbacks_;
    DataProperty<bool> isOsdLabelVisible_;

    // 选中的变量所对应的窗口元素
    std::list<std::weak_ptr<UiLayerTool>> selectedLayerTools_;
    // 更新选中的变量
    void updateSelectVars(
        SubElementEvent &selectedVarsSubElementEvent,
        const VStrSet &selectedVars,
        const DataProperty<bool> &roiMutable,
        std::shared_ptr<LayerManager> layerManager,
        bool enterEditModeForNewLayer);


    // 根据变量更新层对象
#if 0
    void updateLayers(const std::string &layerName,         // 层名
        VStrSet &varNames,                                  // 指向数据对象的变量
        std::list<std::weak_ptr<UiLayerTool>> &layerTools,  // 显示对象
        bool isRefVars);
#endif

    void setupAuthItems();

    void setup2d3dSwitch();

    // 更新层按钮
    void updateLayerMenu();

    EventHolder relativeTaskStatusChangedCallbacks_;
    // 根据变量更新关联的任务
    void updateRelativeTasks();

    // 调整加载图示位置
    void adjustLoadingPostion();

    // 调整工具栏位置
    void adjustToolBarsPosition(bool force=false);

    // 是否参考姿态为空（有姿态变量，但是数量为0）
    bool hasEmptyAttitudes() const;
    bool warnEmptyAttitudes();

    // 工具栏
    int                                          toolbarRows_;
    std::vector<std::pair<QWidget *, QLayout *>> toolbars_;
    std::vector<QWidget *>                       toolbarLines_;
    std::atomic<bool>                            toolbarBlocked_; // 禁止调整工具栏
    std::atomic<bool>                            isToolBarHidden_;// 工具栏隐藏状态

    void drawUnsupported(QPainter &qp, int left, int top, int imageType);

    // 按照视图区窗口比例保存图像
    QImage grabAsWidow();
    // 按照图片原始比例保存图像（利用QWidget窗口抓图的方式，比较慢）
    QImage grabAsImage_byWidget(float zoom, const QSize &maxSize);
    // 按照图片原始比例保存图像（利用QPainter绘制方式，无法绑定工具自身的可视变量）
    QImage grabAsImage_byPainter(float zoom, const QSize &maxSize);
    // 按照图片原始比例保存图像（利用QWidget窗口抓图的方式，比较慢）
    Snapshot grabAsSnapshot_byWidget(float zoom, const QSize &maxSize);
    // 按照图片原始比例保存图像（利用QPainter绘制方式，无法绑定工具自身的可视变量）
    Snapshot grabAsSnapshot_byPainter(float zoom, const QSize &maxSize);

    void assertThread();

    std::shared_ptr<Flow> getFlow() const;
    std::shared_ptr<Task> getTask() const;
    std::shared_ptr<Widget> getWidget() const;
    bool isProjectRunning() const;
    bool warnProjectRunning() const;

    static void onRoiChanged(std::weak_ptr<Roi> wRoi, const boost::any &src);


    // 层信息窗口
    ImageInfoWidget *imageInfoWidget_ = nullptr;
    void updateImageInfoWidget();

    // 获取图片显示子窗口位置
    QPoint imageViewerPos();

    double adjustZoom(double zoom, const QSizeF& imageSize);

    PointCloudViewer *pclViewer_ = nullptr;
    // 启用3d显示窗口
    void setupPclViewer();
    // 选择显示窗口
    void selectViewers(bool selectPclViewer, bool selectImageViewer);
};

void ImageController::Impl::setupAuthItems() {
    AuthItem::bindToObject("edit_flow", thiz_->ui->varSelectorToolbar->ui->selectImage, AuthItem::kValid);
    AuthItem::bindToObject("edit_flow", thiz_->ui->varSelectorToolbar->ui->selectVars, AuthItem::kValid);
    AuthItem::bindToObject("project_parameter", thiz_->ui->varSelectorToolbar->ui->roiMutable, AuthItem::kValid);
}

void ImageController::Impl::setup2d3dSwitch() {
    QMenu *menu2d3d = new QMenu(thiz_);
    QAction *actionShow2D = menu2d3d->addAction(tr("Show 2D viewer only"));
    actionShow2D->setCheckable(true);
    connect(actionShow2D, &QAction::triggered, [=] {
        this->selectViewers(false, true);
    });
    QAction *actionShow3D = menu2d3d->addAction(tr("Show 3D viewer only"));
    actionShow3D->setCheckable(true);
    connect(actionShow3D, &QAction::triggered, [=] {
        this->selectViewers(true, false);
    });
    QAction *actionShowBoth = menu2d3d->addAction(tr("Show both 2D & 3D viewers"));
    actionShowBoth->setCheckable(true);
    connect(actionShowBoth, &QAction::triggered, [=] {
        this->selectViewers(true, true);
    });

    connect(menu2d3d, &QMenu::aboutToShow, [=] {
        bool show2D = !thiz_->ui->imageViewer->isHidden();
        bool show3D = !thiz_->ui->pclViewerContainer->isHidden();
        actionShow2D->setChecked(show2D && !show3D);
        actionShow3D->setChecked(!show2D && show3D);
        actionShowBoth->setChecked(show2D && show3D);
    });

    thiz_->ui->zoomToolbar->ui->switch2d3d->setMenu(menu2d3d);
    thiz_->ui->zoomToolbar->ui->switch2d3d->setPopupMode(QToolButton::InstantPopup);
}

ImageController::ImageController(QWidget *parent)
    : QWidget(parent)
    , zoom_(1)
    , zoomCenter_(0.5, 0.5)
    , imageSize_(0, 0)
    , ui(new Ui::ImageController)
    , impl_(new Impl(this))
{
    ui->setupUi(this);
    ui->showToolbar->parentWidget()->layout()->removeWidget(ui->showToolbar);
    ui->showToolbar->setParent(this);
    ui->showToolbar->move(QPoint(2, 2));
    ui->showToolbar->raise();

    impl_->renderMode_ = Impl::kRenderByUi;
    impl_->features_ = (int)WidgetFeatures::kNone;
    impl_->showCrossLine_ = 0;
    impl_->layerManager_ = std::make_shared<LayerManager>();
    impl_->layerManager_->setEditable(false);
    impl_->toolbarRows_ = 0;
    impl_->toolbarBlocked_ = false;
    impl_->isToolBarHidden_ = false;
    impl_->roiMutable_ = false;
    impl_->newRois_.setVerboseEvent(true);
    //impl_->selectedVarsSubElementEvent_ = std::make_shared<Impl::SubElementEvent>();
    impl_->imageInfoWidget_ = nullptr;

    ui->pclViewerContainer->hide();
    ui->loading->setFrameStyle(QFrame::Panel | QFrame::Sunken);
#ifdef LOADING_USE_MOVIE
    QMovie *movie = new QMovie(":/icons/loading.gif");
    ui->loading->setMovie(movie);
    movie->start();
#else
    ui->loading->setScaledContents(true);
    ui->loading->setPixmap(QPixmap(":/icons/image_blank.png"));
#endif
    impl_->adjustLoadingPostion();

    connect(impl_->layerManager_.get(), &LayerManager::focusIn, this, &ImageController::focusIn);
    connect(impl_->layerManager_.get(), &LayerManager::moveLayer, this, &ImageController::moveLayer);

    auto showLayerInfo = [this](UiLayerTool *uiLayerTool) {
        if (uiLayerTool != nullptr) {
            LOG_DEBUG("focusIn: {}", uiLayerTool->data_->toolClassName());
            if (impl_->imageInfoWidget_)
                impl_->imageInfoWidget_->showLayerInfo(uiLayerTool);
        }
        else {
            LOG_DEBUG("no focusIn");
        }
    };

    connect(impl_->layerManager_.get(), &LayerManager::focusIn, showLayerInfo);
    connect(impl_->layerManager_.get(), &LayerManager::moveLayer, showLayerInfo);

    ui->zoomToolbar->ui->crossButton->setCheckable(true);

    QIcon icon0;
    icon0.addFile(QString::fromUtf8(":/icons/cross.png"), QSize(), QIcon::Normal, QIcon::Off);
    QIcon icon1;
    icon1.addFile(QString::fromUtf8(":/icons/cross2.png"), QSize(), QIcon::Normal, QIcon::Off);
    QIcon icon2;
    icon2.addFile(QString::fromUtf8(":/icons/cross4.png"), QSize(), QIcon::Normal, QIcon::Off);

    ui->varSelectorToolbar->ui->roiMutable->setCheckable(true);
    bindDataToButton(ui->varSelectorToolbar->ui->roiMutable, &impl_->roiMutable_);
    impl_->roiMutable_.onChanged([this] {
        impl_->layerManager_->update();
    });
    // 变量选择工具栏大小可以改变
    connect(ui->varSelectorToolbar, &VarSelectorToolbar::sizeChanged, [this] {
        // 重新调整工具条上的控件位置
        impl_->adjustToolBarsPosition(true);
    });

    connect(ui->zoomToolbar->ui->crossButton, &QToolButton::clicked, [=] {
        impl_->showCrossLine_ = impl_->showCrossLine_ + 1;
        if (impl_->showCrossLine_ > 3)
            impl_->showCrossLine_ = 0;

        if (impl_->showCrossLine_ == 0) {
            ui->zoomToolbar->ui->crossButton->setIcon(icon0);
            ui->zoomToolbar->ui->crossButton->setChecked(false);
        }
        else if (impl_->showCrossLine_ == 1) {
            ui->zoomToolbar->ui->crossButton->setIcon(icon0);
            ui->zoomToolbar->ui->crossButton->setChecked(true);
        }
        else if (impl_->showCrossLine_ == 2) {
            ui->zoomToolbar->ui->crossButton->setIcon(icon1);
            ui->zoomToolbar->ui->crossButton->setChecked(true);
        }
        else if (impl_->showCrossLine_ == 3) {
            ui->zoomToolbar->ui->crossButton->setIcon(icon2);
            ui->zoomToolbar->ui->crossButton->setChecked(true);
        }

        //impl_->showCrossLine_ = ui->zoomToolbar->ui->crossButton->isChecked();
        impl_->layerManager_->update();
    });

    // 绑定任务选择工具
    connect(ui->viewTaskToolbar, &ViewTaskToolbar::taskSelected, [=](const std::shared_ptr<Task> &task) {
        if (impl_->warnProjectRunning())
            return;
        this->setTask(task);
        emit this->taskSelected(task);
    });

    // 绑定ROI工具
    // 新建roi工具条
    connect(ui->roiToolbar, &RoiToolbar::roiActionClicked, [=](const RoiFactory &roiFactory) {

        if (impl_->warnProjectRunning())
            return;

        const std::vector<RoiSpec> &roiSpecs = ui->roiToolbar->getRoiSpecs();
        auto getMatchedSpecs = [&]() -> const RoiSpec * {
            for (const RoiSpec &roiSpec : roiSpecs) {
                if (boost::get<std::string>(roiSpec.roiType_) == roiFactory.roiType_)
                    return &roiSpec;
            }
            return nullptr;
        };

        if (roiSpecs.size() > 0) {
            // 检查是否满足roi类型
            const RoiSpec *roiSpec = getMatchedSpecs();
            if (roiSpec == nullptr) {
                QMessageBox::critical(this, "", tr("roi type not allowed"));
                return;
            }

            // 检查是否超出roi数量
            size_t roiCount = 0;
            const VList<std::shared_ptr<Roi>> &rois = saveRois("normal_roi");
            for (const std::shared_ptr<Roi> &roi : rois) {
                if (roi->roiType_ == roiFactory.roiType_)
                    ++roiCount;
            }

            if (roiCount >= roiSpec->maxNum_) {
                const std::string &roiType = boost::get<std::string>(roiSpec->roiType_);
                QMessageBox::critical(this, "", tr("exceed max allowed count of roi, type = %1").arg(QString::fromStdString(roiType)));
                return;
            }
        }

        this->newRoi(roiFactory, "normal_roi");
        // 强制层设为显示（即使该层已经隐藏）
        impl_->layerManager_->hiddenLayers_.remove("normal_roi");
    });

    // 修改roi参考关系
    connect(ui->roiToolbar, &RoiToolbar::roiRelativeChanged, [=](const VStrSet &variables) {
        if (impl_->warnProjectRunning())
            return;
        for (const std::string &varName : variables) {
            LOG_INFO("roiRelativeChanged: varName = {}", varName);
        }
    });

    auto warnEmptyAttitudes = [this](QObject *, QEvent *) {
        return impl_->warnEmptyAttitudes();
    };
    impl_->roiButtonsFilter_ += promise::addEventListener(ui->roiToolbar->ui->roiButton, QEvent::MouseButtonPress, warnEmptyAttitudes);
    impl_->roiButtonsFilter_ += promise::addEventListener(ui->roiToolbar->ui->roiButton, QEvent::MouseButtonDblClick, warnEmptyAttitudes);
    impl_->roiButtonsFilter_ += promise::addEventListener(ui->roiToolbar->ui->roiRef, QEvent::MouseButtonPress, warnEmptyAttitudes);
    impl_->roiButtonsFilter_ += promise::addEventListener(ui->roiToolbar->ui->roiRef, QEvent::MouseButtonDblClick, warnEmptyAttitudes);
    impl_->roiButtonsFilter_ += promise::addEventListener(ui->labelToolbar->ui->labelButton, QEvent::MouseButtonPress, warnEmptyAttitudes);
    impl_->roiButtonsFilter_ += promise::addEventListener(ui->labelToolbar->ui->labelButton, QEvent::MouseButtonDblClick, warnEmptyAttitudes);

    // 修改roi引用关系
    connect(ui->roiToolbar, &RoiToolbar::roiReferenceChanged, [=](const VStrSet &variables) {
        LOG_INFO("roiRefChanged: variables.size = {}", variables.size());
        //for (const std::string &varName : variables) {
        //    LOG_INFO("roiRefChanged: varName = {}", varName);
        //}
        // 强制层设为显示（即使该层已经隐藏）
        impl_->layerManager_->hiddenLayers_.remove("ref_roi");
    });

    // 绑定标签工具
    connect(ui->labelToolbar, &LabelToolbar::roiActionClicked, [=](const RoiFactory &roiFactory) {
        if (impl_->warnProjectRunning())
            return;

        this->newRoi(roiFactory, "label_roi");
        // 强制层设为显示（即使该层已经隐藏）
        impl_->layerManager_->hiddenLayers_.remove("label_roi");
    });

    // 层信息按钮
    ui->layerInfoButton->setCheckable(true);
    connect(ui->layerInfoButton, &QToolButton::toggled, [=](bool checked) {
        impl_->updateImageInfoWidget();
    });


    // 更新层按钮
    ui->layersButton->setPopupMode(QToolButton::InstantPopup);
    QMenu *menu = new QMenu(ui->layersButton);
    menu->setToolTipsVisible(true);
    ui->layersButton->setMenu(menu);
    QMenu::connect(menu, &QMenu::aboutToShow, [=] {
        impl_->updateLayerMenu();
    });


#if 0
    // 加入层工具
    QMenu *menu = new QMenu(this);
    {
        QAction *action = new QAction(tr("Hide ROI Area"), this);
        action->setCheckable(true);
        //action->setIcon(QIcon(QPixmap(":/icons/variable2.png")));
        action->setToolTip(action->text());
        menu->addAction(action);
        bindDataToObject(action, &impl_->layerManager_->isHideNormalRoi_);
    }
    {
        QAction *action = new QAction(tr("Hide Ref ROI Area"), this);
        action->setCheckable(true);
        //action->setIcon(QIcon(QPixmap(":/icons/roi_ref.png")));
        action->setToolTip(action->text());
        menu->addAction(action);
        bindDataToObject(action, &impl_->layerManager_->isHideRefRoi_);
    }
    {
        QAction *action = new QAction(tr("Hide Label Area"), this);
        action->setCheckable(true);
        //action->setIcon(QIcon(QPixmap(":/icons/roi_labelarea.png")));
        action->setToolTip(action->text());
        menu->addAction(action);
        bindDataToObject(action, &impl_->layerManager_->isHideLabelRoi_);
    }
    {
        QAction *action = new QAction(tr("Hide OSD"), this);
        action->setCheckable(true);
        //action->setIcon(QIcon(QPixmap(":/icons/label.png")));
        action->setToolTip(action->text());
        menu->addAction(action);
        bindDataToObject(action, &impl_->layerManager_->isHideOsd_);
    }

    menu->setToolTipsVisible(true);
    //menu->setToolTip(ui->layersButton->toolTip());
    ui->layersButton->setMenu(menu);
    ui->layersButton->setPopupMode(QToolButton::InstantPopup);
#endif

    // 2d3d切换
    impl_->setup2d3dSwitch();

    // 运行roi状态机
    impl_->layerManager_->initialize(this->ui->imageViewer);

    // 即使不显示缩放组件，还是允许鼠标缩放操作
    std::shared_ptr<RoiFullImage> roiFullImage = std::make_shared<RoiFullImage>();
    bindDataToObject(&roiFullImage->zoom_, &zoom_);
    bindDataToObject(&roiFullImage->zoomCenter_, &zoomCenter_);
    impl_->roiFullImage_
        = std::dynamic_pointer_cast<UiRoiFullImage>(UiRoi::newInstance(impl_->layerManager_, "full_image", roiFullImage, "full_image", false, false));
    if (impl_->roiFullImage_) {
        impl_->roiFullImage_->initialize();
        impl_->roiFullImage_->runMove();
    }


    int features =
        //(int)WidgetFeatures::kCloseButton
        (int)WidgetFeatures::kZoomButtons
        //| (int)WidgetFeatures::kRoiButtons
        //| (int)WidgetFeatures::kLabelButtons
        //| (int)WidgetFeatures::kVarSelector
        | (int)WidgetFeatures::kSelectOutputImage
        //| (int)WidgetFeatures::kSelectVisualVars
        //| (int)WidgetFeatures::kHideToolbar
        ;
    setFeatures(features);

    impl_->setupAuthItems();
}

ImageController::~ImageController() {
    delete impl_->imageInfoWidget_;
    impl_->taskStatusChangedCallbacks_.clear();
    impl_->layerChangedCallbacks_.clear();
    impl_->osdsChangedCallbacks_.clear();
    impl_->refRoisChangedCallbacks_.clear();
    impl_->outputImageBindingCallbacks_.clear();
    impl_->outputImageChangedCallbacks_.clear();
    impl_->inputImageChangedCallbacks_.clear();
    impl_->outputImageVarChangedCallbacks_.clear();
    impl_->selectedVarsChangedCallbacks_.clear();
    impl_->roiMutableChangedCallbacks_.clear();
    impl_->osdLabelVisibleChangedCallbacks_.clear();
    impl_->relativeTaskStatusChangedCallbacks_.clear();
    impl_->selectedVarsSubElementEvent_.clear();
    emit this->aboutToDestroy();

    impl_->layerManager_->close();
    impl_.reset();
    delete ui;
}

void ImageController::setFeatures(int features) {
    impl_->features_ = features;
    impl_->toolbars_.clear();

    // 任务选择（注：kVarSelector有效时，本单独kSelectTasks不起作用）
    if ((features & (int)WidgetFeatures::kSelectTasks) == (int)WidgetFeatures::kNone
        || (features & (int)WidgetFeatures::kSelectOutputImage) != (int)WidgetFeatures::kNone) {
        qSetShow(ui->viewTaskToolbar, "features", false);
    }
    else {
        qSetShow(ui->viewTaskToolbar, "features", true);
        impl_->toolbars_.push_back({ ui->viewTaskToolbar, ui->toolbarEx->layout() });
    }

    // 任务选择
    if ((features & (int)WidgetFeatures::kSelectVisualVars) == (int)WidgetFeatures::kNone
        && (features & (int)WidgetFeatures::kSelectOutputImage) == (int)WidgetFeatures::kNone) {
        qSetShow(ui->varSelectorToolbar, "features", false);
    }
    else {
        qSetShow(ui->varSelectorToolbar, "features", true);
        impl_->toolbars_.push_back({ ui->varSelectorToolbar, ui->toolbarEx->layout() });
    }
    ui->varSelectorToolbar->setFeatures(features);

    // 缩放
    if ((features & (int)WidgetFeatures::kZoomButtons) == (int)WidgetFeatures::kNone) {
        qSetShow(ui->zoomToolbar, "features", false);
    }
    else {
        qSetShow(ui->zoomToolbar, "features", true);
        impl_->toolbars_.push_back({ ui->zoomToolbar, ui->toolbarEx->layout() });
    }

    // ROI区域
    if ((features & (int)WidgetFeatures::kRoiButtons) == (int)WidgetFeatures::kNone) {
        qSetShow(ui->roiToolbar, "features", false);
    }
    else {
        qSetShow(ui->roiToolbar, "features", true);
        impl_->toolbars_.push_back({ ui->roiToolbar, ui->toolbarEx->layout() });
    }

    // Label区域
    if ((features & (int)WidgetFeatures::kLabelButtons) == (int)WidgetFeatures::kNone) {
        qSetShow(ui->labelToolbar, "features", false);
    }
    else {
        qSetShow(ui->labelToolbar, "features", true);
        impl_->toolbars_.push_back({ ui->labelToolbar, ui->toolbarEx->layout() });
    }

    // 关闭按钮
    if ((features & (int)WidgetFeatures::kCloseButton) == (int)WidgetFeatures::kNone) {
        qSetShow(ui->closeButton, "features", false);
    }
    else {
        qSetShow(ui->closeButton, "features", true);
    }

    // 整体隐藏工具条
    if (features == (int)WidgetFeatures::kNone) {
        ui->toolbarEx->hide();
        ui->toolbarHr->hide();
        ui->toolbarHr2->hide();
        impl_->toolbars_.clear();
        ui->showToolbar->hide();
    }
    else {
        ui->toolbarEx->show();
        ui->showToolbar->hide();
        impl_->toolbarLines_.clear();
        impl_->toolbarLines_.push_back(ui->toolbarEx);
        impl_->toolbarRows_ = 1;
        resizeEvent(nullptr);
    }

    // 默认隐藏工具条（但是有显示按钮）
    if (features == (int)WidgetFeatures::kNone
        || (features & (int)WidgetFeatures::kHideToolbar) == (int)WidgetFeatures::kHideToolbar) {
        this->on_hideToolbar_clicked();
    }
    else {
        this->on_showToolbar_clicked();
    }

    if (features == (int)WidgetFeatures::kNone) {
        qSetShow(ui->hideToolbar, "features", false);
        qSetShow(ui->showToolbar, "features", false);
    }

    impl_->updateLayerMenu();
}


// 设定是否只读
void ImageController::setReadOnly(bool isReadOnly) {
    ui->viewTaskToolbar->setReadOnly(isReadOnly);
    ui->varSelectorToolbar->setReadOnly(isReadOnly);
    ui->roiToolbar->setReadOnly(isReadOnly);
    ui->labelToolbar->setReadOnly(isReadOnly);
}


void ImageController::Impl::updateLayerMenu() {

    auto bindDataToAction = [](QAction *qAction, VSet<std::string> *hiddenItems, const std::string &item) {
        return bindDataToObject(qAction, hiddenItems,
            [item](QAction &action, VSet<std::string> &hiddenItems) {
                if (action.isChecked())
                    hiddenItems.remove(item);
                else
                    hiddenItems.add(item);
            },
            [item](QAction &action, VSet<std::string> &hiddenItems) {
                action.setChecked(!hiddenItems.has(item));
            },
            &QAction::changed);
    };


    // 加入层工具
    auto *impl_ = this;
    int layerFeatures = impl_->features_;

    QMenu *menu = thiz_->ui->layersButton->menu();

    struct LayerAction {
        QString menuTitle_;
        std::string layerName_;
        QString iconPath_;
    };
    std::vector<LayerAction> layerActions;

    if ((layerFeatures & (int)WidgetFeatures::kRoiButtons) != (int)WidgetFeatures::kNone) {
        layerActions.push_back({ ImageController::tr("ROI Area"), "normal_roi", ":/icons/variable2.png" });
        layerActions.push_back({ ImageController::tr("Ref ROI Area"), "ref_roi", ":/icons/roi_ref.png" });
    }
    if ((layerFeatures & (int)WidgetFeatures::kLabelButtons) != (int)WidgetFeatures::kNone) {
        layerActions.push_back({ ImageController::tr("Label Area"), "label_roi", ":/icons/roi_labelarea.png" });
    }

    // 加入更多的层
    VMap<std::shared_ptr<UiLayerTool>> &layerTools = impl_->layerManager_->layerTools();
    std::set<std::string> layerNames;
    for (const auto &item: layerTools) {
        const std::string &layerName = item.first;
        //LOG_DEBUG("layerName = {}", layerName);
        layerNames.insert(layerName);
    }
    // 以下几个层固定控制
    layerNames.erase("full_image");
    layerNames.erase("normal_roi");
    layerNames.erase("ref_roi");
    layerNames.erase("label_roi");
    layerNames.erase("selected_var");

    for(const std::string &layerName: layerNames) {
        layerActions.push_back({ QString::fromStdString(layerName), layerName, "" });
    }

    // 比对并更新action列表
    QList<QAction *> actions = menu->actions();
#if 0
    cloneList<std::string, std::vector<LayerAction>::iterator, QList<QAction *>::iterator>(
        layerActions.begin(), layerActions.end(),
        actions.begin(), actions.end(),
        [](const std::vector<LayerAction>::iterator &src) {
            return src->layerName_;
        },
        [](const QList<QAction *>::iterator &des) {
            QAction *action = (*des);
            return action->property("layerName").toString().toStdString();
        },
        [&](const QList<QAction *>::iterator &des) {
            QAction *action = (*des);
            menu->removeAction(action);
            return actions.erase(des);
        },
        [&](const std::vector<LayerAction>::iterator &src, const QList<QAction *>::iterator &des) {
            QAction *action = new QAction(ImageController::tr("Hide %1").arg(src->menuTitle_), menu);
            action->setProperty("layerName", QString::fromStdString(src->layerName_));
            action->setCheckable(true);
            //if(!src->iconPath_.isEmpty())
            //    action->setIcon(QIcon(QPixmap(src->iconPath_)));
            action->setToolTip(action->text());
            menu->addAction(action);
            bindDataToAction(action, &impl_->layerManager_->hiddenLayers_, src->layerName_);

            return actions.insert(des, action);
        },
        nullptr
    );
#else
    std::set<std::string> layerNamesEx;
    for (const LayerAction &layerAction : layerActions) {
        layerNamesEx.insert(layerAction.layerName_);
    }

    // 删除不需要的Action
    std::set<std::string> currentLayerNames;
    for (QAction *action : actions) {
        const QVariant &vLayerName = action->property("layerName");
        if (vLayerName.isValid()) {
            const std::string &layerName = vLayerName.toString().toStdString();
            if (layerNamesEx.find(layerName) == layerNamesEx.end()) {
                menu->removeAction(action);
                action->deleteLater();
            }
            else
                currentLayerNames.insert(layerName);
        }
    }
    // 增加新的Action
    for (const LayerAction &layerAction : layerActions) {
        if (currentLayerNames.find(layerAction.layerName_) == currentLayerNames.end()) {
            QAction *action = new QAction(ImageController::tr("Show %1").arg(layerAction.menuTitle_), menu);
            action->setProperty("layerName", QString::fromStdString(layerAction.layerName_));
            action->setCheckable(true);
            //if(!src->iconPath_.isEmpty())
            //    action->setIcon(QIcon(QPixmap(src->iconPath_)));
            action->setToolTip(action->text());
            action->setChecked(!impl_->layerManager_->hiddenLayers_.has(layerAction.layerName_));
            menu->addAction(action);
            bindDataToAction(action, &impl_->layerManager_->hiddenLayers_, layerAction.layerName_);
        }
    }

    // 增加显示osd labels的选项
    if(menu->actions().size() == 0) {
        QList<QAction *> seprators = menu->findChildren<QAction *>("my_sperator");
        for (QAction *action : seprators) {
            menu->removeAction(action);
            action->deleteLater();
        }
    }
    else {
        QList<QAction *> seprators = menu->findChildren<QAction *>("my_sperator");
        for (QAction *action : seprators) {
            menu->removeAction(action);
            action->deleteLater();
        }
        QAction *seprator = menu->addSeparator();
        seprator->setObjectName("my_sperator");
    }

    QList<QAction *> actionOsdLabelss = menu->findChildren<QAction *>("my_osd_labels");
    for(QAction *action: actionOsdLabelss) {
        menu->removeAction(action);
        action->deleteLater();
    }
    QAction *actionOsdLabels = new QAction(ImageController::tr("Show OSD labels"), menu);
    actionOsdLabels->setObjectName("my_osd_labels");
    actionOsdLabels->setCheckable(true);
    menu->addAction(actionOsdLabels);
    connect(actionOsdLabels, &QAction::triggered, [=](bool checked) {
        impl_->isOsdLabelVisible_ = checked;
        thiz_->update();
    });
    actionOsdLabels->setChecked(impl_->isOsdLabelVisible_);

#endif

    // 层选择按钮
#if 0
    if (menu->actions().size() == 0) {
        if(!thiz_->ui->layersButton->isHidden())
            thiz_->ui->layersButton->hide();
    }
    else {
        if (thiz_->ui->layersButton->isHidden())
            thiz_->ui->layersButton->show();
    }
#endif
}

// 根据变量更新关联的任务
void ImageController::Impl::updateRelativeTasks() {
    this->assertThread();

    std::shared_ptr<Project> project = Project::current();
    if (!project) return;

    std::set<std::shared_ptr<Task>> tasks;
    std::set<std::shared_ptr<Flow>> flows;

    auto getTask = [&](const std::string &varName) {
        // 获取变量对应的任务内部名字
        const std::string &taskName = strSplitGetN(varName, ".", 0);

        if (!strStartWith(taskName, "task_"))
            return;

        const std::shared_ptr<Task> &task = project->objIdCreator_.getObj<Task>(taskName);
        if (task != nullptr) {
            tasks.insert(task);
            auto flow = task->getFlow();
            if (flow)
                flows.insert(flow);
        }
    };

    // 获取可视变量的关联任务
    for (const std::string &varName : this->selectedVars_) {
        getTask(varName);
    }

    // 获取图片变量的关联任务
    if (this->outputImage_ == "[Input Image]") {
        auto widget = this->getWidget();
        if (widget) {
            std::string imageVarName = widget->getOutputImageVar();
            getTask(imageVarName);
        }
    }
    else {
        getTask(this->outputImage_);
    }

    std::weak_ptr<LayerManager> weakGuard = this->layerManager_;
    auto oneShotUpdateWidget = qOneShot(thiz_, [=](const Loc &loc) {
        loc.trace();
        if(weakGuard.lock())
            this->layerManager_->update();
    });

    LOG_DEBUG("update tasks.size() = {}", tasks.size());
    relativeTaskStatusChangedCallbacks_.clear();
    for (const auto &task : tasks) {
        LOG_DEBUG("task = {}", task->toString());
        if (task) {
            relativeTaskStatusChangedCallbacks_ += task->onChanged([oneShotUpdateWidget]() {
                oneShotUpdateWidget.call(LOC);
            });
        }
    }

    // 加入状态兜底
    // 项目中有流程运行完一次，TODO：或有流程处于僵死状态？
    for (const auto &flow : flows) {
        LOG_DEBUG("flow = {}", flow->toString());
        if (flow) {
            relativeTaskStatusChangedCallbacks_ += flow->onChanged([oneShotUpdateWidget]() {
                oneShotUpdateWidget.call(LOC);
            });
        }
    }

}

std::shared_ptr<UiRoi> ImageController::newRoi(const RoiFactory &roiFactory,
    const std::string &layerName) {
    if (impl_->layerManager_->isFocusedOnLayerTool())
        return nullptr; //前置任务未能完成

    // 查找本层的的事件响应器
    VList<std::shared_ptr<Roi>> *rois = nullptr;
    auto eventHolderItr = impl_->layerChangedCallbacks_.find(layerName);
    if (eventHolderItr != impl_->layerChangedCallbacks_.end()) {
        // 绑定层变量
        rois = boost::any_cast<VList<std::shared_ptr<Roi>> *>(eventHolderItr->second->layerTools_);
    }


    std::shared_ptr<UiRoi> uiRoi;
    {
        OnScopeExit onScopeExit = impl_->layerManager_->scopedDisableUpdateGui();
        bool isReadonly = ((impl_->features_ & (int)WidgetFeatures::kReadonly) != 0);
        uiRoi = UiRoi::newInstanceBy(impl_->layerManager_, roiFactory, nullptr, layerName, false, isReadonly);
    }
    if (uiRoi) {
        const std::shared_ptr<Roi> &roi = std::dynamic_pointer_cast<Roi>(uiRoi->data_);

        std::weak_ptr<Roi> wRoi = roi;

        if (eventHolderItr != impl_->layerChangedCallbacks_.end()) {
            eventHolderItr->second->subElementEvent_ += roi->onChanged(BindingData::kEdit, [wRoi](const boost::any &eventValue, const boost::any &src) {
                Impl::onRoiChanged(wRoi, src);
            });
        }

        auto widget = impl_->getWidget();
        if (widget) {

            roi->widget_ = widget;
            if (layerName != "label_roi") {
                // 此处通过widget_决定是否要扩展姿态，TODO：例如：改变 ext_attitude_ 变量决定
                roi->isExtByAttitude_ = true;
            }
            else {
                roi->isExtByAttitude_ = false;
            }
        }

        impl_->layerManager_->runInitialize(uiRoi.get());

        if (rois != nullptr) {
            auto onScopeExit = rois->scopedTriggerSource(Widget::kFromConfigRois);
            rois->push(roi);
        }
    }
    return uiRoi;
}

std::shared_ptr<UiRoi> ImageController::loadRoi(const std::shared_ptr<Roi > &roi,
                                              const std::string &layerName) {
    bool isReadonly = ((impl_->features_ & (int)WidgetFeatures::kReadonly) != 0);

    std::shared_ptr<UiRoi> uiRoi;
    {
        OnScopeExit onScopeExit = impl_->layerManager_->scopedDisableUpdateGui();
        uiRoi = UiRoi::newInstance(impl_->layerManager_, roi->roiType_, roi, layerName, false, isReadonly);
    }

    if (uiRoi) {
        impl_->layerManager_->runEdit(uiRoi.get());
    }
    return uiRoi;
}

void ImageController::Impl::changedSelectedImage() {
    this->assertThread();
    Impl *impl_ = this;
    LOG_INFO("image changed to {}", impl_->outputImage_);

    auto updateSelectedImage = [=] {
        LOG_DEBUG("about to update image");
        if (impl_->outputImage_ == "[Input Image]") {
            auto widget = this->getWidget();
            if (widget) {
                std::string imageVarName = widget->getOutputImageVar();
                thiz_->setImage(imageVarName);
            }
            else {
                thiz_->setImage("");
            }
        }
        else
            thiz_->setImage(impl_->outputImage_);
    };

    impl_->inputImageChangedCallbacks_.clear();
    if (impl_->outputImage_ == "[Input Image]") {
        auto widget = this->getWidget();
        if (widget) {

            std::weak_ptr<LayerManager> weakGuard = this->layerManager_;
            impl_->inputImageChangedCallbacks_ += widget->selectInputImage_.onChanged([=] {
                if(weakGuard.lock())
                    this->changedSelectedImage();
            });
        }
    }

    updateRelativeTasks();
    updateSelectedImage();
};

// 绑定图像变量
void ImageController::bindOutputImage(DataProperty<std::string> &selectVar,                        // 图像变量
                                      bool checkAllTask,                                           // 是否绑定所有任务的变量？
                                      const std::function<void(VariantEnum &)> &makeCustomVariable // 对匹配的变量集合做用户定制
) {
    impl_->assertThread();
    impl_->outputImageBindingCallbacks_.clear();

    // 获取绑定任务的前缀
    std::vector<std::string> includePrefixes;
    if (!checkAllTask) {
        auto widget = impl_->getWidget();
        if (widget)
            includePrefixes.push_back(widget->varPrefix());
    }

    if (std::this_thread::get_id() == TlApplication::getGuiThreadId()) {
        this->ui->varSelectorToolbar->bindOutputImage(selectVar,
                                                      includePrefixes,
                                                      {},
                                                      "",
                                                      "",
                                                      makeCustomVariable);
    }


    std::weak_ptr<LayerManager> weakGuard = impl_->layerManager_;
    impl_->outputImageBindingCallbacks_ += bindDataToObject(&impl_->outputImage_, &selectVar);
    impl_->outputImageBindingCallbacks_ += selectVar.onChanged([=] {
        if(weakGuard.lock())
            impl_->changedSelectedImage();
    });
    impl_->changedSelectedImage();

#if 0
    this->selectImage_.onChanged([=] {
        const std::string &fullName = this->selectImage_.selectedText();

        const std::string &varName = varFromCustomName(fullName);
        std::shared_ptr<VariantMap> global = varGlobalTable();
        global->onChanged(varName, []() {
            LOG_INFO("image changed\n");
        });
    });
#endif
}

// 更新选中的变量
void ImageController::Impl::updateSelectVars(
    SubElementEvent &selectedVarsSubElementEvent,
    const VStrSet &selectedVars,
    const DataProperty<bool> &roiMutable,
    std::shared_ptr<LayerManager> layerManager,
    bool enterEditModeForNewLayer) {

    std::set<std::shared_ptr<Roi>> rois;
    VList<std::shared_ptr<Osd>> osds;

    {
        auto varLock = hi_shared_lock(selectedVars);
        // <1> ROI变量
        const LayerTool::LayerTools &layerTools = LayerTool::listByVarName(selectedVars);
        for (const std::shared_ptr<LayerTool> &layerTool : layerTools) {
            const std::shared_ptr<Roi> &roi = std::dynamic_pointer_cast<Roi>(layerTool);
            if (roi)
                rois.insert(roi);
        }

        // <2> 其他变量

#if 0
        // 这个根据地址去重机制有问题，原因：
        // 有些变量按值存储，转换过程中获取得的值地址可能是临时栈地址，并非原始地址
        // 栈地址复用，导致去重误判
        std::set<void *> objects; //用于去重
        auto appendOsd = [&](const anypro::any &varSelected) {
            if (objects.insert(varSelected.raw_address()).second) {
                std::shared_ptr<Osd> osd = Osd::convertFrom(varSelected);
                if (osd)
                    osds.push_back(osd);
            }
        };

        for (const std::string &varName : this->selectedVars_) {
            // 获取变量对应的显示数据
            LOG_DEBUG("varName = {}", varName);

            // 检测数组变量
            const std::string &varArrayName = varIsArray(varName);
            if (!varArrayName.empty()) {
                // 数组变量
                LOG_DEBUG("found array = {}", varArrayName);
                const anypro::any &varSelectedArray = varGet(varArrayName);
                const auto &varOp = varGetOp(varSelectedArray);
                if (varOp->toVarList) {
                    const std::vector<anypro::any> &vector = varOp->toVarList(varSelectedArray);
                    for (const anypro::any &varSelected : vector) {
                        appendOsd(varSelected);
                    }
                }
            }
            else {
                // 非数组变量
                const anypro::any &varSelected = varGet(varName);
                appendOsd(varSelected);
            }
        }
#else
        auto appendOsd = [&](const anypro::any &varSelected) {
            Osd::appendOsd(osds, varSelected);
            //std::shared_ptr<Osd> osd = Osd::convertFrom(varSelected);
            //if (osd)
            //    osds.push_back(osd);
        };

        std::list<std::string> varArrayNameArr; // 数组变量
        std::list<std::string> varNormalNameArr;// 普通变量
        std::set<std::string> varVectorNameSet; // 形如vector的数组变量
        std::set<std::string> varMapNameSet;    // 形如map的数组变量

        auto varGetMainName = [](const std::string &name) {
            // 查找形如 mainName[...]
            if (strEndWith(name, "]")) {
                // 查找匹配的"["
                int bracketCount = 0;
                for (size_t i = name.size(); i-- != 0;) {
                    if (name[i] == ']') ++bracketCount;
                    else if (name[i] == '[') {
                        --bracketCount;
                        if (bracketCount == 0)
                            return name.substr(0, i);
                    }
                }
            }

            // 查找形如 mainName.subName
            auto pos = name.find_last_of('.');
            if (pos != std::string::npos)
                return name.substr(0, pos);

            return name;
        };

        // 区分数组变量名和普通变量名
        for (const std::string &varName : selectedVars) {
            // 获取变量对应的显示数据
            LOG_DEBUG("varName = {}", varName);
            // 检测数组变量
            const std::string &varArrayName = varIsArray(varName);
            if (!varArrayName.empty()) {
                // 数组变量
                LOG_DEBUG("found array = {}", varArrayName);
                varArrayNameArr.push_back(varArrayName);
            }
            else {
                // 普通变量
                varNormalNameArr.push_back(varName);
            }
        }

        // 先加入数组变量
        for (const std::string &varArrayName : varArrayNameArr) {
            varSharedLock(varArrayName, [&](const anypro::any &varSelectedArray) {
                //const anypro::any &varSelectedArray = varGet(varArrayName);
                const auto &varOp = varGetOp(varSelectedArray);
                if (varOp->toVarList) {
                    varVectorNameSet.insert(varArrayName);
                    //const std::vector<anypro::any> &vector = varOp->toVarList(varSelectedArray);
                    //for (const anypro::any &varSelected : vector) {
                    //    appendOsd(varSelected);
                    //}
                }
                else if (varOp->toVarMap) {
                    varMapNameSet.insert(varArrayName);
                    //const std::map<std::string, anypro::any> &map = varOp->toVarMap(varSelectedArray);
                    //for (const std::pair<std::string, anypro::any> &varSelected : map) {
                    //    appendOsd(varSelected.second);
                    //}
                }

                appendOsd(varSelectedArray);
            });
        }

        // 去重并加入普通变量
        for (const std::string &varName : varNormalNameArr) {
            const std::string &mainName = varGetMainName(varName);
            LOG_DEBUG("varName = {}, mainName = {}", varName, mainName);

            if (varVectorNameSet.find(mainName) != varVectorNameSet.end()) {
                // 进一步判断是否在vector数组中，仅支持数字下标
                std::string index = varName.substr(mainName.length());
                if (index.size() > 1 && index[0] == '.')
                    index = index.substr(1);
                else if (index.size() > 2 && index[0] == '[' && index[index.size() - 1] == ']')
                    index = index.substr(1, index.length() - 2);
                else if(index.size() > 4
                    && index[0] == '[' && index[index.size() - 1] == ']'
                    && index[1] == '"' && index[index.size() - 2] == '"')
                    index = index.substr(2, index.length() - 4);
                LOG_DEBUG("index = {}", index);
                if (index.find_first_not_of("0123456789") == std::string::npos) {
                    LOG_DEBUG("ignore due to duplicated var = {}", varName);
                    continue;
                }
            }
            else if (varMapNameSet.find(mainName) != varMapNameSet.end()) {
                LOG_DEBUG("ignore due to duplicated var = {}", varName);
                continue;
            }

            // 非数组变量
            varSharedLock(varName, [&](const anypro::any &varSelected) {
                //const anypro::any &varSelected = varGet(varName);
                appendOsd(varSelected);
            });
        }



#endif
    }

    bool isChanged = false;
    {
        OnScopeExit onScopeExit = layerManager->layerTools().scopedDisableChangedEvent();
        std::string layerName = "selected_var";

        std::map<std::shared_ptr<LayerTool>, bool> oldTools;
        auto &layerTools = layerManager->layerTools();
        auto it = layerTools.find(layerName);
        for (; it != layerTools.end() && it->first == layerName; ++it) {
            const auto &layerTool = it->second;
            if (layerTool) {
                oldTools.insert({ layerTool->data_, layerTool->isReadonly_ });
            }
        }

        for (const std::shared_ptr<Osd> &osd : osds) {
            // 查找已经存在的，不做处理
            if (oldTools.find(osd) != oldTools.end()) {
                oldTools.erase(osd);
                continue;
            }
            bool isReadonly = true;
            auto uiOsd = UiOsd::newInstance(layerManager, osd->osdType_, osd, layerName, isReadonly);

            if (uiOsd) {
                isChanged = true;
                if (enterEditModeForNewLayer)
                    layerManager->runEdit(uiOsd.get());
            }
        }

        bool isRoiReadonly = !roiMutable;
        std::list<std::shared_ptr<Roi>> newRois;
        for (const std::shared_ptr<Roi> &roi: rois) {
            // 查找已经存在的，不做处理
            auto old = oldTools.find(roi);
            if (old != oldTools.end() && old->second == isRoiReadonly) {
                oldTools.erase(roi);
            }
            else {
                newRois.push_back(roi);
            }
        }

        // 删除不再存在的
        std::set<std::shared_ptr<LayerTool>> oldToolSet;
        for (const auto &item : oldTools) {
            auto roi = item.first;
            oldToolSet.insert(roi);
        }
        size_t removedCount = layerManager->remove(layerName, oldToolSet);
        if (removedCount > 0)
            isChanged = true;

        // 新建roi
        for (const std::shared_ptr<Roi> &roi: newRois) {

            auto uiRoi = UiRoi::newInstance(layerManager, roi->roiType_, roi, layerName, false, isRoiReadonly);
            if (uiRoi) {
                isChanged = true;
                if (enterEditModeForNewLayer)
                    layerManager->runEdit(uiRoi.get());

                std::weak_ptr<Roi> wRoi = roi;

                auto it = selectedVarsSubElementEvent.listeners_.find(wRoi);
                if (it != selectedVarsSubElementEvent.listeners_.end()) {
                    BindingData::removeEventListener(it->second);
                }
                else {
                    it = selectedVarsSubElementEvent.listeners_.insert({ wRoi, {} }).first;
                }
                it->second = roi->onChanged(BindingData::kEdit, [wRoi](const boost::any &eventValue, const boost::any &src) {
                    Impl::onRoiChanged(wRoi, src);
                });
            }
        }

        // 删除不再有效的事件
        for(auto it = selectedVarsSubElementEvent.listeners_.begin();
            it != selectedVarsSubElementEvent.listeners_.end(); ) {
            auto roi = it->first.lock();
            if (!roi || rois.find(roi) == rois.end()) {
                BindingData::removeEventListener(it->second);
                it = selectedVarsSubElementEvent.listeners_.erase(it);
            }
            else {
                ++it;
            }
        }

    }

    if (isChanged) {
        layerManager->layerTools().triggerEvent(BindingData::kReset);
        //this->updateLayerMenu();
    }
    //this->updateLayers("selected_var", this->selectedVars_, this->selectedLayerTools_, false);
}

// 绑定可选显示变量
void ImageController::bindSelectedVars(VStrSet &selectedVars /* 可选显示变量 */) {
    impl_->assertThread();
    LOG_DEBUG("selectedVars.size() = {}", selectedVars.size());

    std::weak_ptr<LayerManager> weakGuard = impl_->layerManager_;
    auto oneShotUpdateSelectVars = qOneShot(this, [=](const Loc &loc) {
        loc.trace();
        if (weakGuard.lock()) {
            impl_->updateRelativeTasks();
            impl_->updateSelectVars(impl_->selectedVarsSubElementEvent_, impl_->selectedVars_, impl_->roiMutable_, impl_->layerManager_, true);
            impl_->layerManager_->update();
        }
    });

    impl_->selectedVars_ = selectedVars;
    oneShotUpdateSelectVars.call(LOC);

    impl_->selectedVarsChangedCallbacks_ = selectedVars.onChanged([=, &selectedVars]() {
        if (!weakGuard.lock()) return;
        //if (impl_->layerManager_->isUpdateGuiDisabled()) return;
        LOG_DEBUG("selectedVars.size() = {}", selectedVars.size());
        impl_->selectedVars_ = selectedVars;
        oneShotUpdateSelectVars.call(LOC);
    });

    // 下来树选择变量改变
    if (std::this_thread::get_id() == TlApplication::getGuiThreadId()) {
        ui->varSelectorToolbar->bindSelectedVars(selectedVars);
        //auto selectedVarsChanged2 = connect(ui->varSelectorToolbar, &VarSelectorToolbar::selectedVarsChanged, [&selectedVars](const VStrSet &variables) {
        //    selectedVars = variables;
        //});
        //impl_->selectedVarsChangedCallbacks_.add(selectedVarsChanged2);
    }
}


// 绑定（聚合的）roi区域是否可修改
void ImageController::bindRoiMutable(DataProperty<bool> &roiMutable) {
    impl_->roiMutableChangedCallbacks_ = bindDataToObject(&impl_->roiMutable_, &roiMutable);
}


// 绑定（聚合的）是否显示OSD标签
void ImageController::bindOsdLabelVisible(DataProperty<bool> &isOsdLabelVisible) {
    impl_->osdLabelVisibleChangedCallbacks_ = bindDataToObject(&impl_->isOsdLabelVisible_, &isOsdLabelVisible);
}


void ImageController::bindRois(
    VList<std::shared_ptr<Roi>> &roisToShow, // 显示的roi数组定义
    VList<std::shared_ptr<Roi>> &roisToSave, // 编辑改动时保存的roi数组定义
    const std::string &layerName,
    bool isRefRoi) {
    impl_->assertThread();
    std::shared_ptr<bool> disabled = std::make_shared<bool>(false);
    VMap<std::shared_ptr<UiLayerTool>> &layerTools = impl_->layerManager_->layerTools();

    // 查找本层的的事件响应器
    auto eventHolderItr = impl_->layerChangedCallbacks_.find(layerName);
    if (eventHolderItr != impl_->layerChangedCallbacks_.end()) {
        // 删除旧的事件响应器
        eventHolderItr->second->layerEvent_.clear();
        eventHolderItr->second->subElementEvent_.clear();
    }
    else {
        eventHolderItr = impl_->layerChangedCallbacks_.insert({ layerName, std::make_shared<Impl::LayerEvent>() }).first;
    }
    eventHolderItr->second->layerTools_ = &roisToShow;

    std::weak_ptr<Impl::LayerEvent> wLayerEvent = eventHolderItr->second;

    // 产生本组件的 roi 区域
    auto updateLayerTool = [this, &layerTools, disabled, &roisToShow, isRefRoi, layerName, wLayerEvent]() {
        //if (!*disabled) {
        //    *disabled = true; // 防止重入
            //OnScopeExit onScopeExit([&] { *disabled = false; });
        {
            auto scoped = layerTools.scopedDisableChangedEvent();

            auto layerEvent = wLayerEvent.lock();
            impl_->layerManager_->remove(layerName);
            if (layerEvent)
                layerEvent->subElementEvent_.clear();

            VList<std::shared_ptr<Roi>> roisToShow_ = hi_copy_locked(roisToShow);
            for (const auto &roi : roisToShow_) {
                bool isReadonly = ((impl_->features_ & (int)WidgetFeatures::kReadonly) != 0);
                std::shared_ptr<UiRoi> uiRoi = UiRoi::newInstance(impl_->layerManager_, roi->roiType_, roi, layerName, isRefRoi, isReadonly);
                if (uiRoi && !isReadonly) {
                    impl_->layerManager_->runEdit(uiRoi.get());
                }

                if (layerEvent) {
                    std::weak_ptr<Roi> wRoi = roi;
                    layerEvent->subElementEvent_ += roi->onChanged(BindingData::kEdit, [wRoi](const boost::any &eventValue, const boost::any &src) {
                        Impl::onRoiChanged(wRoi, src);
                    });
                }
            }
        }
        layerTools.triggerChanged();
    };

    updateLayerTool();

    std::weak_ptr<LayerManager> weakGuard = impl_->layerManager_;


    // 添加新的绑定事件响应（用户编辑 -> rois 数据）
    if (!isRefRoi) {
        eventHolderItr->second->layerEvent_ += layerTools.onChanged(
            [weakGuard, &roisToSave, this, disabled, layerName](BindingData::EventType eventType, const boost::any &eventValue, const boost::any &src) {
            if (!weakGuard.lock()) return;

            bool isSave = false;
            if (src.type() == typeid(Widget::UpdateSource)) {
                auto updateSource = boost::any_cast<Widget::UpdateSource>(src);
                LOG_TRACE("UpdateSource = {}", (int)boost::any_cast<Widget::UpdateSource>(src));
                if (updateSource == Widget::kFromConfigRois) {
                    isSave = true;
                }
            }
            if (!isSave) return;

            VList<std::shared_ptr<Roi>> newRois;
            if (!*disabled) {
                *disabled = true; // 防止重入
                OnScopeExit onScopeExit([&] { *disabled = false; });
                newRois = this->saveRois(layerName);
                LOG_DEBUG("rois size: {} = {}", layerName, newRois.size());
                if (hi_shared_lock(roisToSave, [&] {
                    // 排序比较
                    std::list<std::shared_ptr<Roi>> sortedSave = { roisToSave.begin(), roisToSave.end() };
                    std::list<std::shared_ptr<Roi>> sortedNew = { newRois.begin(), newRois.end() };

                    auto sortFunc = [](const std::shared_ptr<Roi> &l, const std::shared_ptr<Roi> &r) {
                        return l.owner_before(r);
                    };

                    sortedSave.sort(sortFunc);
                    sortedNew.sort(sortFunc);

                    return (sortedSave != sortedNew);
                })) {

                    hi_unique_lock(roisToSave, [&] { roisToSave = newRois; });
                    LOG_DEBUG("rois size = {}", newRois.size());
                    roisToSave.triggerEvent(eventType, eventValue, src);
                }
            }
        });
    }

    // 添加新的绑定事件响应（rois 数据 -> 显示）
    eventHolderItr->second->layerEvent_ += roisToShow.onChanged([this, weakGuard, disabled, layerName, updateLayerTool](BindingData::EventType eventType, const std::string &eventValue) {
        if (!weakGuard.lock()) return;
        //if (impl_->layerManager_->isUpdateGuiDisabled()) return;
        LOG_INFO("eventType = {}", eventType);
        if (eventType == BindingData::kReset
            || (eventType == BindingData::kCustomEvent && eventValue == "run_update")) {
            updateLayerTool();
        }
    });


    auto updateRelativeRoi = [=](const VStrSet &newRoiRelatives) {

    };

    // 添加新的绑定事件响应
    eventHolderItr->second->layerEvent_ += connect(ui->roiToolbar, &RoiToolbar::roiRelativeChanged, [=](const VStrSet &variables) {
        if (weakGuard.lock()) {
            LOG_INFO("roiRelativeChanged: variables.size = {}", variables.size());
            updateRelativeRoi(variables);
        }
    });
}

VList<std::shared_ptr<Roi>> ImageController::saveRois(const std::string &layerName) const {
    VList<std::shared_ptr<Roi>> rois;

    VMap<std::shared_ptr<UiLayerTool>> &layerTools = impl_->layerManager_->layerTools();
    for (auto itr = layerTools.find(layerName);
        itr != layerTools.end() && itr->first == layerName;
        ++itr) {
        const auto &layerTool = itr->second;
        const auto &uiRoi = std::dynamic_pointer_cast<UiRoi>(layerTool);

        if(uiRoi && !uiRoi->data_->isRef_
            && (layerName.empty() || layerName == uiRoi->layerName_))
            rois.push_back(uiRoi->getData());
    }
    return rois;
}

// 绑定引用的Roi对象定义
void ImageController::bindRefRoiVars(VStrSet &refRoiVars /* 引用位置定义 */) {
    LOG_DEBUG("roiRefs.size() = {}", refRoiVars.size());

    // 下来树选择变量改变
    ui->roiToolbar->bindRefRoiVars(refRoiVars);
}


// 绑定Osd对象区域（map key参数为layerName）
void ImageController::bindOsds(VMap<std::shared_ptr<Osd>> &osds // osd位置定义
) {
    impl_->assertThread();
    LOG_DEBUG("osds.size() = {}", osds.size());

    std::weak_ptr<LayerManager> weakGuard = impl_->layerManager_;
    auto oneShotUpdateOsds = qOneShot(this, [&, weakGuard](const Loc &loc) {
        loc.trace();
        if (weakGuard.lock()) {
            impl_->updateOsds(osds, impl_->layerManager_, true);
            impl_->layerManager_->update();
        }
    });

    oneShotUpdateOsds.call(LOC);

    impl_->osdsChangedCallbacks_ = osds.onChanged([=, &osds]() {
        if (!weakGuard.lock()) return;
        //LOG_DEBUG("osds.size() = {}, {}", osds.size(), impl_->layerManager_->isUpdateGuiDisabled());
        //if (impl_->layerManager_->isUpdateGuiDisabled()) return;
        LOG_DEBUG("osds.size() = {}", osds.size());
        oneShotUpdateOsds.call(LOC);
    });
}

// 绑定Osd对象区域（旧办法，需要指定层）
void ImageController::bindOsds(VList<std::shared_ptr<Osd>> &osds, // osd位置定义
    const std::string &layerName) {
    impl_->assertThread();

    std::weak_ptr<LayerManager> weakGuard = impl_->layerManager_;

    auto updateLayerTool = [&osds, this, layerName]() {
        size_t removed = impl_->layerManager_->remove(layerName);
        // 产生本组件的 osd 区域
        bool inserted = false;
        for (const auto &osd : osds) {
            bool isReadonly = ((impl_->features_ & (int)WidgetFeatures::kReadonly) != 0);
            std::shared_ptr<UiOsd> uiOsd = UiOsd::newInstance(impl_->layerManager_, osd->osdType_, osd, layerName, isReadonly);
            if (uiOsd) inserted = true;
            if (uiOsd && !isReadonly) {
                impl_->layerManager_->runEdit(uiOsd.get());
            }
        }

        if (removed > 0 || inserted) {
            //impl_->updateLayerMenu();
        }
    };


    //VList<std::shared_ptr<UiLayerTool>> &layerTools = impl_->layerManager_->layerTools();

    // 查找本层的的事件响应器
    auto eventHolderItr = impl_->layerChangedCallbacks_.find(layerName);
    if (eventHolderItr != impl_->layerChangedCallbacks_.end()) {
        // 删除旧的事件响应器
        eventHolderItr->second->layerEvent_.clear();
        eventHolderItr->second->subElementEvent_.clear();
    }
    else {
        eventHolderItr = impl_->layerChangedCallbacks_.insert({ layerName, std::make_shared<Impl::LayerEvent>() }).first;
    }
    eventHolderItr->second->layerTools_ = &osds;

    updateLayerTool();
    // 添加新的绑定事件响应（数据 => 界面）
    eventHolderItr->second->layerEvent_ += osds.onChanged([=]() {
        if (!weakGuard.lock()) return;
        //if (impl_->layerManager_->isUpdateGuiDisabled()) return;
        updateLayerTool();
    });
}

void ImageController::Impl::updateOsds(
    const VMap<std::shared_ptr<Osd>> &osds,
    std::shared_ptr<LayerManager> layerManager,
    bool enterEditModeForNewLayer) {
    // 快速比较两个集合的差异
    using Value = std::pair<std::string, std::shared_ptr<Osd>>;
    using SrcItr = VMap<std::shared_ptr<Osd>>::iterator;
    using DesItr = VMap<std::weak_ptr<UiOsd>>::iterator;


    bool isChanged = false;

    {
        VMap<std::shared_ptr<Osd>> osdsCopy = hi_copy_locked(osds);

        OnScopeExit onScopeExit = layerManager->layerTools().scopedDisableChangedEvent();
        cloneList<Value, SrcItr, DesItr>(
            osdsCopy.begin(), osdsCopy.end(),
            osdsEx_.begin(), osdsEx_.end(),
            [](const SrcItr &it) -> Value {
                return *it;
            }, [](const DesItr &it) -> Value {
                std::shared_ptr<UiOsd> uiLayerTool = it->second.lock();
                return { it->first, std::dynamic_pointer_cast<Osd>(uiLayerTool ? uiLayerTool->data_ : nullptr) };
            }, [&](const DesItr &it) {
                // 删除图像对象
                isChanged = true;
                std::shared_ptr<UiLayerTool> uiLayerTool = it->second.lock();
                if (uiLayerTool) uiLayerTool->remove();
                return osdsEx_.erase(it);
            }, [&](const SrcItr &sit, const DesItr &dit) {
                // 新增图像对象
                isChanged = true;
                const std::string &layerName = sit->first;
                const std::shared_ptr<Osd> &layerTool = sit->second;
                std::shared_ptr<UiOsd> uiLayerTool = nullptr;

    #if 0   // TODO：看需要是否要扩展到所有可视类型
                std::shared_ptr<Roi> roi = std::dynamic_pointer_cast<Roi>(layerTool);
                if (roi != nullptr) {
                    bool isReadonly = true;
                    uiLayerTool = UiRoi::newInstance(layerManager, roi->roiType_, roi, layerName, isRefVars, isReadonly);
                }
    #endif

                std::shared_ptr<Osd> osd = std::dynamic_pointer_cast<Osd>(layerTool);
                if (osd != nullptr) {
                    bool isReadonly = ((this->features_ & (int)WidgetFeatures::kReadonly) != 0);
                    uiLayerTool = UiOsd::newInstance(layerManager, osd->osdType_, osd, layerName, isReadonly);
                }

                if (uiLayerTool && enterEditModeForNewLayer) {
                    layerManager->runEdit(uiLayerTool.get());
                }

                std::pair<std::string, std::weak_ptr<UiOsd>> dValue = { layerName, uiLayerTool };
                return osdsEx_.insert(dit, dValue).first;
            },
            nullptr);
    }

    if (isChanged && enterEditModeForNewLayer) {
        layerManager->layerTools().triggerEvent(BindingData::kReset);
        // 更新层菜单
        //this->updateLayerMenu();
    }
}


// 更新变量自动osd
// 包括：姿态变量，data和config中的变量
void ImageController::Impl::updateVarOsds(
    std::shared_ptr<LayerManager> layerManager,
    bool enterEditModeForNewLayer) {
    auto task = this->task_.lock();
    auto widget = (task ? task->widget_ : nullptr);
    if (!task || !widget)
        return;

    VMap<std::shared_ptr<Osd>> osdsEx;
    static const size_t MAX_VAR_NAME_LEN = 256;

    auto appendOsd = [&](std::vector<std::string> &reCheckNames, const std::string &name, const anypro::any &varSelected) {
        const auto &varOp = varGetOp(varSelected);
        auto lock = hi_shared_lock(varOp->mutexProxy(varSelected));

        const std::string *pVarName = anypro::rawCastPointer<std::string>(varSelected);
        if (pVarName != nullptr) {
            // 先尝试转换成内部变量名
            std::string varName = varFromCustomName(*pVarName);
            // 尝试当作指向变量的变量看待
            if (varName.size() > MAX_VAR_NAME_LEN) {
            }
            else if (std::find_if(varName.begin(), varName.end(), [](char ch) {
                    return !std::isprint(static_cast<unsigned char>(ch));
                }) != varName.end()) {
                // 包含不可打印字符，肯定不是变量名
            }
            else {
                reCheckNames.push_back(varName);
            }
        }
        else {
            Osd::appendOsd(osdsEx, name, varSelected);
        }
    };


    // 自动加入姿态变量
    {
        auto varLock = hi_shared_lock(*widget);
        const Widget::RefAttitudes &attitudes = widget->getAttitudes();
        LOG_DEBUG("widget = {}, attitudes.size() = {}, {}", widget, attitudes.hasRefVar_, attitudes.attitudes_.size());

        // 自动加入姿态变量
        const std::string &layerName = QObject::tr("attitude").toStdString();

        bool isFirst = true;
        if (attitudes.hasRefVar_) {
            for (const auto &attitude : attitudes.attitudes_) {
                if (attitude != nullptr) {
                    std::shared_ptr<Osd> osd = Osd::convertFrom(attitude);
                    if (osd) {
                        osd->isFirstInArray_ = isFirst;
                        osdsEx.insert({ layerName, osd });
                        isFirst = false;
                    }
                }
            }
        }
    }

    // 自动加入配置变量
    std::vector<std::string> reCheckNames;
    {
        auto lock = hi_shared_lock(*widget->cfgTable_);
        for (const auto &item : *widget->cfgTable_) {
            const std::string &varName = item.first;

            if (strEndWith(varName, "_"))
                continue; // 隐藏变量不显示

            if (varName == "rois0")
                continue; //osds和rois表单独处理

            // 姿态变量已经特别处理了
            if (varName == "roiAttitudes_") continue;

            const anypro::any &varValue = item.second;
            appendOsd(reCheckNames, varName, varValue);
        }
    }

    // 自动加入数据变量
    {
        auto lock = hi_shared_lock(*task->datTable_);
        for (const auto &item : *task->datTable_) {
            const std::string &varName = item.first;

            if (strEndWith(varName, "_"))
                continue; // 隐藏变量不显示

            if (varName == "osds" || varName == "rois")
                continue; //osds和rois表单独处理

            const anypro::any &varValue = item.second;
            appendOsd(reCheckNames, varName, varValue);
        }
    }

    // 加入指向变量名的变量
    //std::vector<std::string> reCheckNames2;
    for (const std::string &varName : reCheckNames) {
        if (varName.empty()) continue;

        //const std::string &layerName = fmt::format("data: {}", varName);
        const std::string &varName2 = varFromCustomName(varName);
        varSharedLock(varName2, [&](const anypro::any &varSelected) {
            //const anypro::any &varSelected = varGetEx(varName);
            const auto &varOp = varGetOp(varSelected);
            auto lock = hi_shared_lock(varOp->mutexProxy(varSelected));
            if (!varSelected.empty())
                Osd::appendOsd(osdsEx, varToCustomName(varName), varSelected);
        });
    }
    //reCheckNames2.clear();
    reCheckNames.clear();

    bool isChanged = false;
    {
        OnScopeExit onScopeExit = layerManager->layerTools().scopedDisableChangedEvent();
        std::string layerNamePrefix = ImageController::tr("var:").toStdString();
        size_t removedCount = layerManager->removeByLayerPrefix(layerNamePrefix);
        if (removedCount > 0)
            isChanged = true;

        for (const auto &item : osdsEx) {
            const std::string &varName = item.first;
            const std::shared_ptr<Osd> &osd = item.second;
            bool isReadonly = true;
            std::string layerName = fmt::format("{}{}", layerNamePrefix, varName);
            auto uiOsd = UiOsd::newInstance(layerManager, osd->osdType_, osd, layerName, isReadonly);

            if (uiOsd && enterEditModeForNewLayer) {
                isChanged = true;
                layerManager->runEdit(uiOsd.get());
            }
        }
    }

    if (isChanged && enterEditModeForNewLayer) {
        layerManager->layerTools().triggerEvent(BindingData::kReset);
        // 更新层菜单
        //this->updateLayerMenu();
    }
    //this->updateLayers("selected_var", this->selectedVars_, this->selectedLayerTools_, false);
}


void ImageController::setFlow(const std::shared_ptr<Flow> &flow) {
    impl_->flow_ = flow;
    ui->viewTaskToolbar->setFlow(flow);
    //ui->varSelectorToolbar->setFlow(flow);
}

void ImageController::setTask(const std::shared_ptr<Task> &task) {
    impl_->assertThread();
    // 显示函数
    if (impl_->getTask() == task) return;

    impl_->taskStatusChangedCallbacks_.clear();
    impl_->layerChangedCallbacks_.clear();
    impl_->refRoisChangedCallbacks_.clear();
    impl_->roisChangedCallbacks_.clear();

    // 移除除全屏层、变量选择层外的所有层
    VMap<std::shared_ptr<UiLayerTool>> layerTools = impl_->layerManager_->layerTools();
    for (const auto &item : layerTools) {
        const std::shared_ptr<UiLayerTool> &layerTool = item.second;
        if (layerTool != std::dynamic_pointer_cast<UiLayerTool>(impl_->roiFullImage_)
            && layerTool->layerName_ != "selected_var") {
            impl_->layerManager_->remove(layerTool.get());
        }
    }

    std::weak_ptr<LayerManager> weakGuard = impl_->layerManager_;

    std::string layerNamePrefix = ImageController::tr("var:").toStdString();
    std::string layerName = fmt::format("{}{}", layerNamePrefix, "roiAttitudes");
    if (task) {
        impl_->layerManager_->setEditable(true);
        // 添加工具不显示的层
        if (task->widget_) {
            impl_->layerManager_->setHiddenLayer(task->widget_->hiddenLayers_);
        }
        impl_->layerManager_->hiddenLayers_.add(layerName);
    }
    else {
        impl_->layerManager_->setEditable(false);
        impl_->layerManager_->hiddenLayers_.remove(layerName);
    }

    if (task) {
        impl_->task_ = task;

        auto wTask = impl_->task_;
        impl_->taskStatusChangedCallbacks_ += task->onChanged([wTask, weakGuard, this]() {
            if (!weakGuard.lock()) return;
            auto task = wTask.lock();
            if (!task || !task->isRunning_) {
                showLoading(false);
            }
        });


        bool canSelectImage = ((impl_->features_ & (int)WidgetFeatures::kSelectOutputImage) != (int)WidgetFeatures::kNone)
            || ((impl_->features_ & (int)WidgetFeatures::kSelectTasks) != (int)WidgetFeatures::kNone);

        // 绑定ROI工具
        if (canSelectImage && task && task->widget_) {

            this->setColorCache(task->widget_->getColorCache());

            ui->roiToolbar->setRoiSpecs(task->widget_->getRoiSpecs());

            bindRois(task->widget_->rois_, task->widget_->rois_, "normal_roi", false);
            bindRois(task->widget_->labelAreas_, task->widget_->labelAreas_, "label_roi", false);
            bindRefRoiVars(task->widget_->refRoiVars_);
            bindRois(task->widget_->refRois_, task->widget_->refRois_, "ref_roi", true);
            bindOsds(task->widget_->osds_, "osd");
            bindOsds(task->widget_->osdsEx_);

            impl_->roisChangedCallbacks_ += task->widget_->rois_.onChanged([=](BindingData::EventType eventType, const boost::any &eventValue, const boost::any &src) {
                if (src.type() == typeid(Widget::UpdateSource)) {
                    auto updateSource = boost::any_cast<Widget::UpdateSource>(src);
                    LOG_TRACE("UpdateSource = {}", (int)boost::any_cast<Widget::UpdateSource>(src));
                    if (updateSource == Widget::kFromConfigRois) {
                        task->widget_->updateRois0(updateSource);
                    }
                }
            });

            impl_->roisChangedCallbacks_ += task->widget_->roiAttitudes_->onChanged([=](BindingData::EventType eventType, const boost::any &eventValue, const boost::any &src) {
                if (src.type() == typeid(Widget::UpdateSource)) {
                    auto updateSource = boost::any_cast<Widget::UpdateSource>(src);
                    LOG_TRACE("UpdateSource = {}", (int)boost::any_cast<Widget::UpdateSource>(src));
                    if (updateSource == Widget::kFromConfigAttitudes) {
                        task->widget_->updateAttitude();
                        task->widget_->updateRois0(updateSource);
                    }
                }
            });

            impl_->refRoisChangedCallbacks_ += task->widget_->refRoiVars_.onChanged([=] {
                task->widget_->updateRefRois();
            });

            impl_->roisChangedCallbacks_ += task->widget_->rois0_.onChanged([=] {
                LOG_DEBUG("rois0.size() = {}", task->widget_->rois0_.size());
            });
        }
    }
}

// 获取附着的将流程参数
std::shared_ptr<Flow> ImageController::getFlow() const {
    return impl_->getFlow();
}

// 获取附着的将任务参数
std::shared_ptr<Task> ImageController::getTask() const {
    return impl_->getTask();
}

std::shared_ptr<Widget> ImageController::getWidget() const {
    return impl_->getWidget();
}

std::shared_ptr<Image> ImageController::Impl::getImageByVarName() {
    // 获取图像
    const anypro::any &aImage = varGet(imageVarName_);
    try {
        std::shared_ptr<Image> image = anypro::parameter_cast<std::shared_ptr<Image>>(aImage);
        return image;
    }
    catch (const anypro::bad_any_cast &ex) {
        (void)ex;
    }
    return nullptr;
}

// 设置（或更新）显示的图片
void ImageController::setImage(const std::string &imageVarName) {
    impl_->assertThread();
    LOG_DEBUG("imageVarName = {}", imageVarName);
    impl_->imageVarName_ = imageVarName;



    std::weak_ptr<LayerManager> weakGuard = impl_->layerManager_;

    auto oneShotSetImage = qOneShot(this, [=](const Loc &loc) {
        loc.trace();
        if (weakGuard.lock()) {
            auto image = impl_->getImageByVarName();
            setImage(image);
        }
    });

    impl_->outputImageVarChangedCallbacks_.clear();
    impl_->outputImageVarChangedCallbacks_ += varGlobalTable()->onChanged(imageVarName, [=] {
        oneShotSetImage.call(LOC);
    });

    auto image = impl_->getImageByVarName();
    setImage(image);
}

// 设置（或更新）显示的图片
void ImageController::setImage(const std::shared_ptr<Image> &image) {
    impl_->assertThread();

    // 现有的点云数据
    auto oldPointCloud = std::make_shared<std::shared_ptr<TlPointCloud>>();
    auto oldImage = impl_->image_.lock();

    LOG_INFO("this = {}, image old = {}, new = {}", this, oldImage, image);

    if (oldImage) {
        *oldPointCloud = oldImage->pointCloud_.get();
    }

    impl_->image_ = image;

    std::weak_ptr<LayerManager> weakGuard = impl_->layerManager_;
    auto oneShotUpdateWidget = qOneShot(this, [=](const Loc &loc) {
        loc.trace();
        if (weakGuard.lock()) {
            bool selectPclViewer = false;
            bool selectImageViewer = false;

            std::shared_ptr<Image> image = impl_->image_.lock();
            if (image) {
                // 判断是否显示3d点云数据
                auto pointCloud = image->pointCloud_.get();
                if (pointCloud && !pointCloud->empty()) {
                    selectPclViewer = true;
                }

                // 判断是否显示2d图像数据
                const cv::Mat &mat = image->image_.get();
                if (!mat.empty()) {
                    selectImageViewer = true;
                }
            }

            if (!selectPclViewer)
                selectImageViewer = true;
            impl_->selectViewers(selectPclViewer, selectImageViewer);

            if (selectPclViewer) {
                auto pointCloud = image->pointCloud_.get();
                if (*oldPointCloud != pointCloud) {
                    LOG_INFO("addOrUpdatePointCloud {} {}", *oldPointCloud, pointCloud);
                    *oldPointCloud = pointCloud;
                    impl_->pclViewer_->addOrUpdatePointCloud(*pointCloud, "cloud");
                    impl_->pclViewer_->render();
                }
            }

            impl_->layerManager_->update();
        }
    });

    impl_->outputImageChangedCallbacks_.clear();
    if (image) {
        impl_->outputImageChangedCallbacks_ += image->onChanged([=] {
            if (weakGuard.lock()) {
                emit this->imageUpdated(image);
                oneShotUpdateWidget.call(LOC);
            }
        });
    }

    if (image && !image->empty() && image->width() > 0 && image->height() > 0) {
        this->imageSize_ = imageSize(*image);
        this->showLoading(false);
    }
    else {
        this->imageSize_ = { 0, 0 };
    }

    emit this->imageUpdated(image);
    oneShotUpdateWidget.call(LOC);
}


// 获取当前显示的图片
std::shared_ptr<Image> ImageController::getImage() const {
    return impl_->image_.lock();
}


// 获取第一个任务名作为窗体名
QString ImageController::getName() {
    return tr("Image Viewer");
}

void ImageController::on_refreshButton_clicked() {
    auto widget = impl_->getWidget();
    if (widget) {
        showLoading(true);
        widget->forceRunOnceEx(Widget::kOnlyThis);
    }
}

void ImageController::on_zoomInButton_clicked() {
    double zoom = zoom_ * ZOOM_STEP;
    if(std::isfinite(zoom))
        zoom_ = impl_->adjustZoom(zoom, imageSize_);

    impl_->layerManager_->update();
    LOG_DEBUG("zoom = {}, zoomCenter = {}\n", zoom_, zoomCenter_);

    //QPointF zoomCenter = UiRoiFullImage::adjustZoomCenter(zoomCenter_, zoom_);
    //if (zoomCenter_ != zoomCenter) {
    //    zoomCenter_ = zoomCenter;
    //}
}

void ImageController::on_zoomOutButton_clicked() {
    double zoom = zoom_ / ZOOM_STEP;
    if (std::isfinite(zoom))
        zoom_ = impl_->adjustZoom(zoom, imageSize_);
    impl_->layerManager_->update();
    LOG_DEBUG("zoom = {}, zoomCenter = {}\n", zoom_, zoomCenter_);

    //QPointF zoomCenter = UiRoiFullImage::adjustZoomCenter(zoomCenter_, zoom_);
    //if (zoomCenter_ != zoomCenter) {
    //    zoomCenter_ = zoomCenter;
    //}
}

void ImageController::on_selectButton_clicked() {
    if (impl_->roiFullImage_)
        impl_->roiFullImage_->runSelectImageArea();
}

void ImageController::on_fullButton_clicked() {
    zoom_ = 1;
    zoomCenter_ = cv::Point2f(0.5, 0.5);
    impl_->layerManager_->update();
}


void ImageController::on_zoomSameButton_clicked() {
    zoom_ = 1;
    //zoomCenter_ = cv::Point2f(0.5, 0.5);

    auto image = impl_->image_.lock();
    if (!image || image->empty())
        return;
    QSizeF fullViewSize = imageSize(*image);
    QSizeF windowSize = this->ui->imageViewer->size();

    auto getMaxFixedImageSize = [&](const QSizeF &imageSize, const QSizeF &windowSize) {
        // 计算图像位于窗口内的最大适配大小（显示尺寸）
        QSizeF maxFixedImageSize;
        if (imageSize.width() == 0 || imageSize.height() == 0) {
            maxFixedImageSize = windowSize;
        }
        else if (windowSize.width() * imageSize.height() < imageSize.width() * windowSize.height()) {
            // 窗口较窄
            maxFixedImageSize.setWidth(windowSize.width());
            maxFixedImageSize.setHeight(imageSize.height() * windowSize.width() / imageSize.width());
        }
        else {
            // 窗口较宽
            maxFixedImageSize.setHeight(windowSize.height());
            maxFixedImageSize.setWidth(imageSize.width() * windowSize.height() / imageSize.height());
        }
        return maxFixedImageSize;
    };
    const QSizeF &maxFixedImageSize = getMaxFixedImageSize(fullViewSize, windowSize);


    // 计算放大后的图像大小（显示尺寸）
    double zoom;
    if (maxFixedImageSize.width() > maxFixedImageSize.height())
        zoom = fullViewSize.width() / maxFixedImageSize.width();
    else
        zoom = fullViewSize.height() / maxFixedImageSize.height();

    LOG_INFO("maxFixedImageSize = {}, fullViewSize = {}, zoom = {}", maxFixedImageSize, fullViewSize, zoom);
    if (std::isnormal(zoom))
        zoom_ = zoom;

    impl_->layerManager_->update();
}

void ImageController::on_saveButton_clicked(bool isSaveImageWithRoiOsd) {
    LOG_INFO("isSaveImageWithRoiOsd = {}", isSaveImageWithRoiOsd);
    std::shared_ptr<Image> image = impl_->image_.lock();
    if (!(image && !image->empty() && image->width() > 0 && image->height() > 0)) {
        QMessageBox::warning(this, "", tr("no image"));
    }
    else if(!isSaveImageWithRoiOsd) {
        // 仅保存图像
        QString qPath = QFileDialog::getSaveFileName(this, tr("Save image to ..."), "",
            tr("PNG File(*.png);;BMP File(*.bmp);;JPG File(*.jpg)"));
        if (qPath.length() == 0)
            return;

        std::string path;
#ifdef _WIN32
        path = (const char *)qPath.toLocal8Bit();
#else
        path = qPath.toStdString();
#endif

        std::vector<int> params;
        if (qPath.toLower().endsWith(".jpg")) {
            params.push_back(cv::IMWRITE_JPEG_QUALITY);
            params.push_back(85);
        }

        if (!cv::imwrite(path, image->image_.get(), params)) {
            QMessageBox::critical(this, "", tr("Failed to save image!"));
        }
    }
    else {
        // 保存图像和roi, osd等
        QString qPath = QFileDialog::getSaveFileName(this, tr("Save image to ..."), "",
            tr("PNG File(*.png);;BMP File(*.bmp);;JPG File(*.jpg)"));
        if (qPath.length() == 0)
            return;

        QImage image = this->saveToPixmap(false, 1, QSize());

        int quality = -1;
        if (qPath.toLower().endsWith(".jpg")) {
            quality = 85;
        }

        if (!image.save(qPath, nullptr, 85)) {
            QMessageBox::critical(this, "", tr("Failed to save image!"));
        }
    }
}

void ImageController::on_closeButton_clicked() {
    //此处不删除，应该由包含ImageController的窗口处理
    //this->deleteLater();
}

void ImageController::on_hideToolbar_clicked() {
    for (QWidget *toolbarEx : impl_->toolbarLines_) {
        toolbarEx->hide();
    }
    this->ui->toolbarEx->hide();
    this->ui->toolbarHr->hide();
    this->ui->toolbarHr2->hide();
    this->ui->showToolbar->show();
    impl_->isToolBarHidden_ = true;
}

void ImageController::on_showToolbar_clicked() {
    for (QWidget *toolbarEx : impl_->toolbarLines_) {
        toolbarEx->show();
    }
    this->ui->toolbarHr->show();
    this->ui->toolbarHr2->show();
    this->ui->showToolbar->hide();
    impl_->isToolBarHidden_ = false;
    resizeEvent(nullptr);
}

void ImageController::paintEvent(QPaintEvent *event) {
    (void)event;
    QPainter qp(this);
    if (impl_->renderMode_ == Impl::kRenderByUi) {
        QStyleOption opt;
        opt.initFrom(this);
        style()->drawPrimitive(QStyle::PE_Widget, &opt, &qp, this);
    }

    //qp.setRenderHints(QPainter::TextAntialiasing);
    //if(image_) qp.drawImage(QPoint(0, 0), *image_);

    //LOG_DEBUG("paint {}", this->size());

    // 在中间画布上显示图像和ROI
    //QRect targetRect = this->ui->imageViewer->rect();
    QPoint targetPos = impl_->imageViewerPos();

    std::shared_ptr<Image> image = impl_->image_.lock();
    if (!image) return;

    const std::shared_ptr<TlPointCloud> &pointCloud = image->pointCloud_.get();
    if (impl_->pclViewer_ && pointCloud && !pointCloud->empty()) {
        // 无需多言，impl_->pclViewer_会自己显示
    }

    cv::Mat mat = image->image_.get();
    if (!mat.empty() && mat.cols > 0 && mat.rows > 0) {

        // 移除loading动图
        if (impl_->renderMode_ == Impl::kRenderByUi) {
            showLoading(false);
        }

        QRectF imageCroppedRect; // 图像裁剪区域
        QRectF windowShowArea;   // 相对于窗口的显示位置和大小
        QRectF fullViewRect;
        QSizeF imageOriSize = imageSize(*image);
        getZoomRect(imageOriSize,
                    this->imageViewerRect().size(),
                    cv2qt(zoomCenter_),
                    zoom_,
                    &imageCroppedRect,
                    &windowShowArea,
                    &fullViewRect);

        if (fullViewRect.width() < imageOriSize.width()) {
            qp.setRenderHints(QPainter::SmoothPixmapTransform);
        }
        else {
            qp.setRenderHints(QPainter::TextAntialiasing);
        }

#if 1
        if (imageCroppedRect.width() > 0 && imageCroppedRect.height() > 0) {
            bool isUnsupported = false;
            QImage qImage = matToQImage(mat, 1, QSize(), &isUnsupported);

            int width = windowShowArea.width();
            int height = windowShowArea.height();
            int top = targetPos.y() + windowShowArea.y();
            int left = targetPos.x() + windowShowArea.x();
            QRectF targetRectF = QRectF(left, top, width, height);
            qp.drawImage(targetRectF, qImage, imageCroppedRect);

            if (isUnsupported) {
                impl_->drawUnsupported(qp, left + 5, top + 5, mat.type());
            }
        }
#else
        cv::Range rowRange = { (int)(imageCroppedRect.top()), (int)(imageCroppedRect.bottom() + 2) };
        cv::Range colRange = { (int)(imageCroppedRect.left()), (int)(imageCroppedRect.right() + 2) };

        if (rowRange.start < 0) rowRange.start = 0;
        if (rowRange.end >= mat.rows) rowRange.end = mat.rows;
        if (colRange.start < 0) colRange.start = 0;
        if (colRange.end >= mat.cols) colRange.end = mat.cols;

        LOG_DEBUG("rowRange = {}, colRange = {}", rowRange, colRange);
        LOG_DEBUG("imageCroppedRect = {}", imageCroppedRect);
        if (imageCroppedRect.width() > 0 && imageCroppedRect.height() > 0) {
            cv::Mat croppedImage = (mat)(rowRange, colRange);
            cv::Mat resizedImage;
            const cv::Size2f &windowShowSize = qt2cv(windowShowArea.size());

            // colRange 可能比 imageCroppedRect.width() 略微大一点
            // rowRange 可能比 imageCroppedRect.height() 略微大一点
            const cv::Size &imageResizeTo = {
                (int)(windowShowSize.width * colRange.size() / (float)imageCroppedRect.width() + 0.5),
                (int)(windowShowSize.height * rowRange.size() / (float)imageCroppedRect.height() + 0.5)
            };

            LOG_DEBUG("croppedImage = {}, windowShowSize = {}", croppedImage.size(), windowShowSize);

            cv::resize(croppedImage, resizedImage, imageResizeTo, 0, 0, cv::INTER_AREA);
            LOG_DEBUG("resizedImage = {}", resizedImage.size());

            // 抠出次像素位置
            int xoffset = (int)(0.5 + (imageCroppedRect.left() - colRange.start) * resizedImage.cols / croppedImage.cols);
            int yoffset = (int)(0.5 + (imageCroppedRect.top() - rowRange.start) * resizedImage.rows / croppedImage.rows);

            cv::Range colRange2(xoffset, (int)(xoffset + windowShowSize.width + 0.5));
            cv::Range rowRange2(yoffset, (int)(yoffset + windowShowSize.height + 0.5));

            // 显示位置
            int showTop = targetPos.y() + windowShowArea.y();
            int showLeft = targetPos.x() + windowShowArea.x();

            LOG_DEBUG("rowRange2 = {}, colRange2 = {}", rowRange2, colRange2);

            // 超出范围微调
            if (rowRange2.start < 0) {
                showTop += rowRange2.start;
                rowRange2.start = 0;
            }
            if (rowRange2.end > resizedImage.rows) rowRange2.end = resizedImage.rows;

            if (colRange2.start < 0) {
                showLeft += colRange2.start;
                colRange2.start = 0;
            }
            if (colRange2.end > resizedImage.cols) colRange2.end = resizedImage.cols;

            QRect showRect = { colRange2.start, rowRange2.start, colRange2.size(), rowRange2.size() };

            //cv::Mat newImage = resizedImage(rowRange2, colRange2);
            //LOG_DEBUG("newImage = {}", newImage.size());
            //QImage image = QImage(newImage.data, newImage.cols, newImage.rows, newImage.step, QImage::Format_BGR888);
            QImage image = QImage(resizedImage.data, resizedImage.cols, resizedImage.rows, resizedImage.step, QImage::Format_BGR888);

            //int width = windowShowArea.width();
            //int height = windowShowArea.height();
            //targetRect = QRect(showLeft, shwoTop, width, height);
            //LOG_DEBUG("targetRect = {}", targetRect);
            qp.drawImage(QPoint{ showLeft, showTop }, image, showRect);
        }
#endif
    }

    qp.setClipRect(this->imageViewerRect());
    qp.translate(targetPos);

    //impl_->updateRefRois();
    //if (impl_->renderMode_ == Impl::kRenderByUi) {

    // 自动加入姿态变量
        OnScopeExit onScopeExit = impl_->layerManager_->scopedDisableUpdateGui();
        impl_->updateSelectVars(impl_->selectedVarsSubElementEvent_, impl_->selectedVars_, impl_->roiMutable_, impl_->layerManager_, true);
        impl_->updateVarOsds(impl_->layerManager_, true);
    //}

    qp.setRenderHints(QPainter::Antialiasing);
    impl_->layerManager_->isOsdLabelVisible_ = impl_->isOsdLabelVisible_;
    impl_->layerManager_->paint(qp, true);

    // 画十字线
    if (impl_->showCrossLine_ > 0) {
        qp.setRenderHints(QPainter::Antialiasing, false);
        qp.setRenderHints(QPainter::TextAntialiasing, false);
        // 画中间十字
        QPen pen;
        pen.setColor(QColor(255, 0, 0));
        pen.setWidth(1);
        pen.setStyle(Qt::PenStyle::SolidLine);
        pen.setCapStyle(Qt::PenCapStyle::RoundCap);
        pen.setJoinStyle(Qt::PenJoinStyle::RoundJoin);
        qp.setPen(pen);

#if 1
        // 图像处画线
        QSizeF size = impl_->layerManager_->imageSize();
        int showCrossLine = impl_->showCrossLine_;

        qreal gridX = size.width() / (showCrossLine + 1);
        qreal gridY = size.height() / (showCrossLine + 1);
        for (int i = 0; i < showCrossLine; ++i) {
            qreal x = gridX * (i + 1);
            QLineF line({ x, 0 }, { x, size.height() });
            line = impl_->layerManager_->imageToWidget(line);
            qp.drawLine(line);
        }
        for (int i = 0; i < showCrossLine; ++i) {
            qreal y = gridY * (i + 1);
            QLineF line({ 0, y }, { size.width(), y });
            line = impl_->layerManager_->imageToWidget(line);
            qp.drawLine(line);
        }

#else
        // 鼠标出画线
        QPoint pos = this->mapFromGlobal(QCursor::pos());
        pos -= targetPos;
        qp.drawLine(QPoint{ pos.x(), 0 }, QPoint{ pos.x(), this->height() });
        qp.drawLine(QPoint{ 0, pos.y() }, QPoint{ this->width(), pos.y() });
#endif
    }

}

void ImageController::focusInEvent(QFocusEvent *event) {
    // ImageController一般被其他父窗口包装使用，
    // 因此改 focusPolicy = NoFucs，此段代码应该跑不到
    //LOG_DEBUG("focusInEvent {}\n", event);
    this->raise();
    emit focusIn(nullptr);
    QWidget::focusInEvent(event);
}



// 调整工具栏位置
void ImageController::Impl::adjustToolBarsPosition(bool force) {
    Impl *impl_ = this;

    if (impl_->toolbarBlocked_) return; //不调整

    if (impl_->toolbars_.size() > 0) {
        // 调整工具栏大小
        int width = thiz_->width();
        int cols = std::max(1, width / 250);
        // 工具栏数目
        int rows = ((int)impl_->toolbars_.size() + cols - 1) / cols;
        LOG_INFO("width = {}, rows,cols = {},{}, oldrows = {}, {}",
            thiz_->width(), rows, cols,
            impl_->toolbarRows_, impl_->toolbarLines_.size());

        if (force || impl_->toolbarRows_ != rows) {
            // 调整工具栏行数
            QVBoxLayout *vLayout = dynamic_cast<QVBoxLayout *>(thiz_->layout());

            // 获取下一个toolbar的layout中的栏位
            int indexOf1stToolbar = 0;
            for (int indexOf1stToolbar = 0; indexOf1stToolbar < vLayout->count(); ++indexOf1stToolbar) {
                QWidget *widget = vLayout->itemAt(indexOf1stToolbar)->widget();
                if (widget == thiz_->ui->toolbarEx) break;
            }
            if (indexOf1stToolbar < vLayout->count())
                ++indexOf1stToolbar;

            for (int i = impl_->toolbarRows_; i < rows; ++i) {
                QWidget *toolbarEx = new QWidget(thiz_);
                vLayout->insertWidget(indexOf1stToolbar++, toolbarEx);

                toolbarEx->setObjectName(QString::fromUtf8("toolbarEx"));
                toolbarEx->setMinimumSize(QSize(0, 28));
                toolbarEx->setMaximumSize(QSize(16777215, 28));
                QHBoxLayout *horizontalLayout = new QHBoxLayout(toolbarEx);
                horizontalLayout->setSpacing(6);
                horizontalLayout->setObjectName(QString::fromUtf8("horizontalLayout"));
                horizontalLayout->setContentsMargins(0, 0, 0, 6);

                QWidget *expanding = new QWidget();
                QSizePolicy sizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
                sizePolicy.setHorizontalStretch(0);
                sizePolicy.setVerticalStretch(0);
                sizePolicy.setHeightForWidth(expanding->sizePolicy().hasHeightForWidth());
                expanding->setSizePolicy(sizePolicy);
                horizontalLayout->addWidget(expanding);

                impl_->toolbarLines_.push_back(toolbarEx);
                if (impl_->isToolBarHidden_)
                    toolbarEx->hide();
                else
                    toolbarEx->show();
            }
            LOG_INFO("impl_->toolbarLines_.size() = {}", impl_->toolbarLines_.size());

            // 调整工具栏
            for (int i = 0; i < (int)impl_->toolbars_.size(); ++i) {
                auto &it = impl_->toolbars_[i];
                QWidget *toolbar = it.first;
                QLayout *layout = it.second;
                int row = i / cols;

                LOG_INFO("row = {}, rows = {}", row, rows);
                if (row >= rows)
                    abort();

                QHBoxLayout *newLayout = dynamic_cast<QHBoxLayout *>(impl_->toolbarLines_[row]->layout());
                layout->removeWidget(toolbar);

                int index = i % cols;
                if (row == 0) ++index; // 第一行最左侧有个缩进按钮
                newLayout->insertWidget(index, toolbar);
                it.second = newLayout;
            }

            // 删除多余的工具栏
            for (int i = rows; i < impl_->toolbarRows_; ++i) {
                impl_->toolbarLines_[i]->deleteLater();
            }
            impl_->toolbarLines_.resize(rows);

            impl_->toolbarRows_ = rows;
        }
    }
}

// 是否参考姿态为空（有姿态变量，但是数量为0）
bool ImageController::Impl::hasEmptyAttitudes() const {
    auto widget = this->getWidget();
    if (widget) {
        return widget->hasEmptyAttitudes();
    }
    return false;
}

bool ImageController::Impl::warnEmptyAttitudes() {
    TlApplication::assertGuiThread();
    bool ret = hasEmptyAttitudes();

    if (ret) {
        QMessageBox::warning(thiz_, "", tr(
            "Reference attitude variable was selected, but the set is empty.\n\n"
            "To continue to configure, unselect the reference attitude, or try to run until the attitudes set is available."
        ));
    }

    return false;
}


void ImageController::resizeEvent(QResizeEvent *event) {
    impl_->adjustToolBarsPosition();

    // 调整动画图示位置
    impl_->adjustLoadingPostion();

    if (event != nullptr) {
        QWidget::resizeEvent(event);
    }
}




void ImageController::wheelEvent(QWheelEvent *event) {
    OnScopeExit onScopeExit([this, event] {
        QWidget::wheelEvent(event);
    });

    auto image = impl_->image_.lock();
    if (!image || image->empty())
        return;

    // 获取鼠标位置，滚动幅度
    int delta = wheelEventDelta(event);
    QPoint pos = wheelEventPos(event);
    pos = ui->imageViewer->mapFrom(this, pos);

    if (!ui->imageViewer->rect().contains(pos))
        return;

    QRectF imageCroppedRect; // 图像裁剪区域：相对于原图的位置和大小
    QRectF windowShowArea;   // 图像裁剪区域：相对于窗口显示的位置和大小
    QRectF fullViewRect;     // 图像全图区域：相对于窗口显示的位置和大小

    QSizeF imageOriginalSize = imageSize(*image);
    if (imageOriginalSize == QSizeF(0, 0))
        return;

    getZoomRect(imageOriginalSize,
        this->ui->imageViewer->size(),
        cv2qt(zoomCenter_),
        zoom_,
        &imageCroppedRect,
        &windowShowArea,
        &fullViewRect);

    // <1> 验证中心点位置
    const QPointF &windowCenter = { ui->imageViewer->width() / 2.0, ui->imageViewer->height() / 2.0 };
    const QPointF &centerInFullView1 = qTransformCoordinate(
        fullViewRect.topLeft(), // 新坐标系原点在原坐标系的坐标
        1,                      // 新坐标系x方向相对原坐标系的x的缩放比例
        1,                      // 新坐标系y方向相对原坐标系的y的缩放比例
        0,                      // 新坐标系相对于原坐标系的弧度
        windowCenter);
    QPointF centerInFullView2 = { fullViewRect.width() * zoomCenter_->x,
                                  fullViewRect.height() * zoomCenter_->y };
    LOG_DEBUG("verify center = {}, {}", centerInFullView1, centerInFullView2);

    // <2> 鼠标位置转到转到原图位置
    const QPointF &posInFullView = widgetToImage(fullViewRect, fullViewRect.size(), pos);
    const QPointF &posOriginal = widgetToImage(fullViewRect, imageOriginalSize, pos);

    LOG_DEBUG("imageOriginalSize = {}", imageOriginalSize);
    LOG_DEBUG("imageCroppedRect = {}", imageCroppedRect);
    LOG_DEBUG("windowShowArea = {}", windowShowArea);
    LOG_DEBUG("fullViewRect = {}", fullViewRect);
    LOG_DEBUG("pos = {}", pos);
    LOG_DEBUG("posOriginal = {}", posOriginal);

    // <3> 计算新的放大倍数
    LOG_DEBUG("wheel {}, {}\n", delta, pos);
    double newZoom;
    if (delta < 0) {
        double tmp = ::pow(ZOOM_STEP, (double)-delta / 100.0);
        newZoom = zoom_ / tmp;
        LOG_DEBUG("tmp = {}. newZoom = {}\n", tmp, newZoom);
        if (std::isfinite(newZoom)) {
            newZoom = impl_->adjustZoom(newZoom, imageSize_);
            if (newZoom < impl_->fZoomMinValue_) newZoom = impl_->fZoomMinValue_;
        }
    }
    else if (delta > 0) {
        double tmp = ::pow(ZOOM_STEP, (double)delta / 100.0);
        newZoom = zoom_ * tmp;
        if (std::isfinite(newZoom)) {
            newZoom = impl_->adjustZoom(newZoom, imageSize_);
            LOG_DEBUG("tmp = {}. zoom = {}\n", tmp, newZoom);
        }
    }
    double zoomMul = newZoom / zoom_; // 相比上次的放大倍数

    if (!std::isfinite(zoomMul)) {
        // 数据不对，直接返回
        QWidget::wheelEvent(event);
        return;
    }

    ///////=========== 计算新的中心点位置（比例）==============////////////

    // <4> 计算鼠标在新全图中的显示位置
    QPointF newPosInFullView = { posInFullView.x() * zoomMul,
                                 posInFullView.y() * zoomMul };
    // <5> 计算新全图区域
    QRectF newFullViewRect = {          // 图像新全图区域：相对于窗口显示的位置和大小
        fullViewRect.x() + posInFullView.x() - newPosInFullView.x(),
        fullViewRect.y() + posInFullView.y() - newPosInFullView.y(),
        fullViewRect.width() * zoomMul,
        fullViewRect.height() * zoomMul
    };

    // <6> 计算窗口中心点在新全图中的位置
    const QPointF &centerInNewFullView = qTransformCoordinate(
        newFullViewRect.topLeft(), // 新坐标系原点在原坐标系的坐标
        1,                         // 新坐标系x方向相对原坐标系的x的缩放比例
        1,                         // 新坐标系y方向相对原坐标系的y的缩放比例
        0,                         // 新坐标系相对于原坐标系的弧度
        windowCenter);
    LOG_DEBUG("ui->image rect = {}", ui->imageViewer->rect());
    LOG_DEBUG("center = {}, {}, {}", ui->imageViewer->rect().center(),
                                     windowCenter, centerInNewFullView);
    cv::Point2d newZoomCenter = cv::Point2d{ centerInNewFullView.x() / newFullViewRect.width(),
                               centerInNewFullView.y() / newFullViewRect.height() };

    if (std::isfinite(newZoomCenter.x) && std::isfinite(newZoomCenter.y) && std::isfinite(newZoom)) {
        zoomCenter_ = newZoomCenter;
        zoom_ = newZoom;
    }

    impl_->layerManager_->update();
}


void ImageController::keyPressEvent(QKeyEvent *event) {
    switch (event->key()) {
    case Qt::Key_Equal:
        on_fullButton_clicked();
        break;
    case Qt::Key_Escape:
        //this->saveToPixmap(false); // just a test, remove it!
        break;
    default:;
    }
    QWidget::keyPressEvent(event);
}



void ImageController::showEvent(QShowEvent *) {
    //impl_->insertDisplayer();
    //if (impl_->pclViewer_) {
    //    impl_->pclViewer_->render();
    //}
}

void ImageController::hideEvent(QHideEvent *) {
    PTI;
    //impl_->removeDisplayer();
}

void ImageController::closeEvent(QCloseEvent *) {
    PTI;
    //impl_->removeDisplayer();
}


// 调整加载图示位置
void ImageController::Impl::adjustLoadingPostion() {
    return; // 采用布局自动调整了
    if (!thiz_->ui->loading->isHidden()) {
        QSize size = thiz_->ui->imageViewer->size();
        QSize loadingSize = thiz_->ui->loading->size();
        QPoint center = { (size.width() - loadingSize.width()) / 2,
            (size.height() - loadingSize.height()) / 2 };
        thiz_->ui->loading->move(center);
    }
}

// 显示/或隐藏“加载中”动图
void ImageController::showLoading(bool isShow) {
    if (isShow && ui->loading->isHidden()) {
        impl_->adjustLoadingPostion();
        ui->loading->show();
        ui->loading->raise();
#ifdef LOADING_USE_MOVIE
        ui->loading->movie()->start();
#endif
    }
    else if (!isShow && !ui->loading->isHidden()) {
#ifdef LOADING_USE_MOVIE
        ui->loading->movie()->stop();
#endif
        ui->loading->hide();
    }
}

// 设置颜色值缓存器
void ImageController::setColorCache(const std::shared_ptr<ColorCache> &colorCache) {
    impl_->layerManager_->setColorCache(colorCache);
}

// 设置颜色值缓存器（已废弃，保持API兼容）
void ImageController::setColorCache(const std::shared_ptr<ColorCache> *colorCache) {
    if (colorCache != nullptr && *colorCache != nullptr) {
        impl_->layerManager_->setColorCache(*colorCache);
    }
}


void ImageController::Impl::drawUnsupported(QPainter &qp, int left, int top, int imageType) {

    // 图像上显示不支持信息
    qp.save();
    QPen pen;
    pen.setColor(Qt::red);
    qp.setPen(pen);
    const QString &text = tr(
        "Unsupported cv::Mat type = %1\n"
        "Current supported types are --\n"
        "  CV_8UC1 for Grayscale8\n"
        "  CV_8UC3 for BGR888\n"
        "  CV_8UC4 for BGRA888\n"
    ).arg(imageType);

    const QFontMetrics &fm = qp.fontMetrics();
    QRect textRect = fm.boundingRect(text);
    textRect = fm.boundingRect(textRect, Qt::TextWordWrap, text);
    textRect.moveTo(QPoint(left, top));
    qp.drawText(textRect, text);
    qp.restore();
}


// 按照视图区窗口比例保存图像
QImage ImageController::Impl::grabAsWidow() {
    QList<QWidget *> children2 = thiz_->ui->imageViewer->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly);
    QList<QWidget *> hiddenChildren;

    OnScopeExit onScopeExit([&] {
        // 恢复窗口和子窗口状态
        this->toolbarBlocked_ = false;
        this->renderMode_ = Impl::kRenderByUi;
    });

    // 隐藏imageViewer的子窗口
    this->toolbarBlocked_ = true;
    this->renderMode_ = Impl::kRenderAsGrabWindow;

    QRect grabRect = QRect(imageViewerPos(), thiz_->ui->imageViewer->size());
    this->renderMode_ = Impl::kRenderAsGrabWindow;

    QImage pixMap(thiz_->ui->imageViewer->size(), QImage::Format_RGB888);
    QPainter painter(&pixMap);

    auto start = now();
    thiz_->render(&painter, QPoint(), grabRect, RenderFlag::DrawWindowBackground);
    auto duration = now() - start;
    LOG_INFO("render = {} ms", duration);

    return pixMap;
}

// 按照图片原始比例保存图像
QImage ImageController::Impl::grabAsImage_byWidget(float grabZoom, const QSize &maxSize) {
    // 工具配置框里，可视变量由工具自己解决
    std::shared_ptr<Image> image = this->image_.lock();
    if (!(image && !image->empty() && image->width() > 0 && image->height() > 0))
        return QImage();

    //LOG_DEBUG("{}x{}", image->width(), image->height());

    // 获取窗口和子窗口状态
    //const QPoint &imageViewerTop = thiz_->ui->imageViewer->pos();
    //const QSize &imageViewerSize = thiz_->ui->imageViewer->size();
    QSize imageSize = ::imageSize(*image);
    if (grabZoom > 0 && grabZoom < 1) {
        imageSize *= grabZoom;
    }
    if(!maxSize.isEmpty()) {
        // 缩小到maxSize
        imageSize.scale(maxSize, Qt::AspectRatioMode::KeepAspectRatio);
    }
    //LOG_DEBUG("imageSize = {}", imageSize);

    //const QByteArray &geo = thiz_->saveGeometry();
    double zoom = thiz_->zoom_;
    cv::Point2f zoomCenter = thiz_->zoomCenter_;

    OnScopeExit onScopeExit0 = thiz_->zoom_.scopedDisableChangedEvent();
    OnScopeExit onScopeExit1 = thiz_->zoomCenter_.scopedDisableChangedEvent();

    OnScopeExit onScopeExit([&] {
        // 恢复窗口和子窗口状态
        thiz_->zoomCenter_ = zoomCenter;
        thiz_->zoom_ = zoom;
        this->toolbarBlocked_ = false;
        this->renderMode_ = Impl::kRenderByUi;
    });

    // 隐藏子窗口，只保留imageViewer，并且调整到和图片一样大
    this->renderMode_ = Impl::kRenderAsGrabImage;
    this->toolbarBlocked_ = true;
    thiz_->zoom_ = 1;
    thiz_->zoomCenter_ = { 0.5, 0.5 };

    LOG_DEBUG("imageSize = {}, {}, {}", imageSize, thiz_->size(), thiz_->ui->imageViewer->size());

    QRect grabRect = QRect(imageViewerPos(), imageSize);
    //PTW;

#if 0
    float devicePixelRatio = static_cast<QApplication *>(QApplication::instance())->devicePixelRatio();
    QPixmap pixMap(imageSize * devicePixelRatio);
    pixMap.setDevicePixelRatio(devicePixelRatio);
    QPainter painter(&pixMap);
    QRect rect{ {}, imageSize };
    thiz_->render(&painter, QPoint(), rect);
#elif 1

    QImage pixMap(imageSize, QImage::Format_RGB888);
    pixMap.setDevicePixelRatio(1);
    QPainter painter(&pixMap);
    //QRect rect{ {}, imageSize };

    this->grabSize_ = imageSize;
    auto start = now();
    thiz_->render(&painter, QPoint(), grabRect, RenderFlag::DrawWindowBackground);
    auto duration = now() - start;
    LOG_INFO("render = {} ms", duration);
#else
    const QPixmap &pixMap = thiz_->grab(grabRect);
#endif

    LOG_DEBUG("{}, {}, {}", pixMap.devicePixelRatio(),
        pixMap.devicePixelRatioF(),
        pixMap.size());

    if (pixMap.size() != imageSize) {
        return pixMap.scaled(imageSize);
    }
    else {
        return pixMap;
    }
}


QImage ImageController::Impl::grabAsImage_byPainter(float zoom, const QSize &maxSize) {
    // 图像托盘里，可视变量为 selectedVars_
    std::shared_ptr<Image> image = this->getImageByVarName();
    if (!(image && !image->empty() && image->width() > 0 && image->height() > 0))
        return QImage();

    bool isUnsupported = false;
    cv::Mat mat = image->image_;
    QSize oriSize = cv2qt(mat.size());
    QImage drawImage = matToQImage(mat, zoom, maxSize, &isUnsupported);

    QPainter painter(&drawImage);
    painter.setClipRect(0, 0, drawImage.width(), drawImage.height());

    if (isUnsupported) {
        this->drawUnsupported(painter, 5, 5, mat.type());
    }

    SubElementEvent selectedVarsSubElementEvent;
    VStrSet selectedVars = hi_copy_locked(this->selectedVars_);
    DataProperty<bool> roiMutable = false;
    std::shared_ptr<LayerManager> layerManager = std::make_shared<LayerManager>();
    OnScopeExit onScopeExit = layerManager->scopedDisableUpdateGui();

    layerManager->initialize(&painter, oriSize);
    this->updateSelectVars(selectedVarsSubElementEvent, selectedVars, roiMutable, layerManager, false);

    painter.setRenderHints(QPainter::Antialiasing);
    layerManager->paint(painter, true);

    LOG_INFO("drawImage = {}, {}", drawImage.isNull(), drawImage.size());
    return drawImage;
}


// 按照图片原始比例保存图像（利用QWidget窗口抓图的方式，比较慢）
Snapshot ImageController::Impl::grabAsSnapshot_byWidget(float zoom, const QSize &maxSize) {
    return Snapshot(); // not supported
}

// 按照图片原始比例保存图像（利用QPainter绘制方式，无法绑定工具自身的可视变量）
Snapshot ImageController::Impl::grabAsSnapshot_byPainter(float zoom, const QSize &maxSize) {
    std::shared_ptr<Image> image = this->getImageByVarName();
    if (!(image && !image->empty() && image->width() > 0 && image->height() > 0))
        return Snapshot();

    std::shared_ptr<LayerManager> layerManager = std::make_shared<LayerManager>();
    layerManager->setEditable(false);
    Snapshot snapshot;
    snapshot.image_ = image->image_;
    snapshot.zoom_ = zoom;
    snapshot.maxSize_ = maxSize;
    snapshot.layerManager_ = layerManager;

    SubElementEvent selectedVarsSubElementEvent;
    VStrSet selectedVars = hi_copy_locked(this->selectedVars_);
    DataProperty<bool> roiMutable = false;
    OnScopeExit onScopeExit = layerManager->scopedDisableUpdateGui();

    //layerManager->initialize(&painter, cv2qt(image->image_.size()));
    this->updateSelectVars(selectedVarsSubElementEvent, selectedVars, roiMutable, layerManager, false);

    snapshot.layerManager_ = layerManager;
    return snapshot;
}



// 保存显示图片（isExactAsWindow: true, 窗口原样显示; isExactAsWindow, 调整到图片范围显示）
QImage ImageController::saveToPixmap(bool isExactAsWindow, float zoom, const QSize &maxSize) {
    QImage image;
    if (isExactAsWindow)
        image = impl_->grabAsWidow();
    else if (impl_->getTask())
        image = impl_->grabAsImage_byWidget(zoom, maxSize);
    else
        image = impl_->grabAsImage_byPainter(zoom, maxSize);

#if 0
    // 测试：保存到内存数据
    QByteArray byteArray;
    QBuffer buffer(&byteArray);
    buffer.open(QIODevice::WriteOnly);
    pixMap.save(&buffer, "PNG");
    buffer.close();
#endif

#if 0
    // 测试：保存到文件
    image.save("imageController.png", "PNG");
#endif

    return image;
}

Snapshot ImageController::saveToSnapshot(float zoom, const QSize &maxSize) {
    if (impl_->getTask())
        return impl_->grabAsSnapshot_byWidget(zoom, maxSize);
    else
        return impl_->grabAsSnapshot_byPainter(zoom, maxSize);
}

std::shared_ptr<LayerManager> ImageController::getLayerManager() {
    return impl_->layerManager_;
}

// 更新层菜单
void ImageController::updateLayerMenu() {
    impl_->updateLayerMenu();
}

QRect ImageController::imageViewerRect() const {
    if (impl_->renderMode_ == Impl::kRenderAsGrabImage) {
        return QRect(impl_->imageViewerPos(), impl_->grabSize_);
    }
    else {
        return QRect{
            impl_->imageViewerPos(),
            this->ui->imageViewer->size()
        };
    }
}

QPoint ImageController::imageViewerRectPos0() const{
    return impl_->imageViewerPos();
}

QPoint ImageController::imageViewerPosFrom(const QWidget* source, const QPoint& pos) const
{
    return ui->imageViewer->mapFrom(source, pos);
}

QPoint ImageController::imageViewerPosTo(const QWidget* dest, const QPoint& pos) const
{
    return ui->imageViewer->mapTo(dest, pos);
}

QPointF ImageController::imageViewerPosFrom(const QWidget* source, const QPointF& pos) const
{
    return ui->imageViewer->mapFrom(source, pos.toPoint());
}

QPointF ImageController::imageViewerPosTo(const QWidget* dest, const QPointF& pos) const
{
    return ui->imageViewer->mapTo(dest, pos.toPoint());
}

// 图片缩放后实际显示区域（图像坐标）
QRectF ImageController::zoomRect() const {
    QSizeF imageOriginalSize = imageSize_;

    double width = imageOriginalSize.width() / zoom_;
    double height = imageOriginalSize.height() / zoom_;

    double centerX = imageOriginalSize.width() * this->zoomCenter_->x;
    double centerY = imageOriginalSize.height() * this->zoomCenter_->y;

    double x = centerX - width / 2.0;
    double y = centerY - height / 2.0;

    return QRect(x, y, width, height);
}

// 设置图片缩放后实际显示区域（图像坐标）
void ImageController::setZoomRect(const QRectF &imageRect) {


    QSizeF imageOriginalSize = imageSize_;
    //if (x < 0) x = 0;
    //if (rx > imageOriginalSize.width()) rx = imageOriginalSize.width();
    //if (y < 0) y = 0;
    //if (ry > imageOriginalSize.height()) ry = imageOriginalSize.height();

    double zoom = std::min(imageOriginalSize.width() / imageRect.width(),
        imageOriginalSize.height() / imageRect.height());
    QPointF zoomCenter = { imageRect.center().x() / imageOriginalSize.width(),
                           imageRect.center().y() / imageOriginalSize.height() };

#define MIN_ZOOM_SIZE 10
    if (zoom * imageOriginalSize.width() > MIN_ZOOM_SIZE
        && zoom * imageOriginalSize.height() > MIN_ZOOM_SIZE
        && zoomCenter.x() >= 0 && zoomCenter.x() < 1
        && zoomCenter.y() >= 0 && zoomCenter.y() < 1) {
        this->zoom_ = zoom;
        this->zoomCenter_ = qt2cv(zoomCenter);
        impl_->layerManager_->update();
    }

    LOG_INFO("imageRect = {}, imageSize = {}", imageRect, imageOriginalSize);
}

// 图片缩放中心（图像坐标）
QPointF ImageController::zoomCenter() const {
    QSizeF imageOriginalSize = imageSize_;

    double centerX = imageOriginalSize.width() * this->zoomCenter_->x;
    double centerY = imageOriginalSize.height() * this->zoomCenter_->y;

    return QPointF(centerX, centerY);
}

// 设置图片缩放中心（图像坐标）
void ImageController::setZoomCenter(const QPointF &point) {
    QSizeF imageOriginalSize = imageSize_;
    QPointF zoomCenter = { point.x() / imageOriginalSize.width(),
                           point.y() / imageOriginalSize.height() };
    this->zoomCenter_ = qt2cv(zoomCenter);
    impl_->layerManager_->update();
}


// 评估避开主图区的位置
QPoint ImageController::getAvoidanceZone(QWidget *widget) const {
    // 检查左侧空间是否足够
    QPoint imagePos = this->pos();
    imagePos = this->mapToGlobal(imagePos);
    QSize imageSize = this->size();

    QPoint popupPos = widget->pos();
    QSize popupSize = widget->size();

#if QT_VERSION < QT_VERSION_CHECK(5, 10, 0)
    QRect screenRect = qApp->desktop()->availableGeometry(widget);
    QRect *screen = &screenRect;
#else
    QScreen *screen = qApp->screenAt(widget->pos());
#endif

    int imageCenterX = imagePos.x() + imageSize.width() / 2;

    int y = popupPos.y();
    if (screen != nullptr) {
        if (y + popupSize.height() > screen->size().height()) {
            y = screen->size().height() - popupSize.height();
            if (y < 0)
                y = 0;
        }
    }

    if (popupPos.x() < imageCenterX) {
        // 尽量靠左
        if (imagePos.x() >= popupSize.width()) {
            // 放左侧
            return QPoint{ imagePos.x() - popupSize.width(), y };
        }
        else if (screen != nullptr
            && imagePos.x() + imageSize.width() + popupSize.width() <= screen->size().width()) {
            // 放右侧
            return QPoint{ imagePos.x() + imageSize.width(), y };
        }
    }
    else {
        // 尽量靠右
        if (screen != nullptr
            && imagePos.x() + imageSize.width() + popupSize.width() <= screen->size().width()) {
            // 放右侧
            return QPoint{ imagePos.x() + imageSize.width(), y };
        }
        else if (imagePos.x() >= popupSize.width()) {
            // 放左侧
            return QPoint{ imagePos.x() - popupSize.width(), y };
        }
    }

    if (screen != nullptr) {
        if (screen->size().width() - (imagePos.x() + imageSize.width()) < imagePos.x()) {
            // 左侧空间大，尽量放左侧
            return QPoint{ 0, y };
        }
        else {
            // 左侧空间大，尽量放右侧
            return QPoint{ screen->size().width() - popupSize.width(), y };
        }
    }

    // 没辙了，放左侧
    return QPoint{ 0, y };
}



void ImageController::Impl::assertThread() {
    if (thiz_->thread() != QThread::currentThread()) {
        const std::string error = fmt::format("current thread {} is not ImageController thread", std::this_thread::get_id());
        LOG_ERROR(error);
        throw std::runtime_error(error);
    }
}

std::shared_ptr<Flow> ImageController::Impl::getFlow() const {
    return this->flow_.lock();
}

std::shared_ptr<Task> ImageController::Impl::getTask() const {
    return this->task_.lock();
}

std::shared_ptr<Widget> ImageController::Impl::getWidget() const {
    auto task = this->getTask();
    if (task) return task->widget_;
    else return nullptr;
}

bool ImageController::Impl::isProjectRunning() const {
    // 已绑定流程时的判断
    auto task = getTask();
    auto flow = (task ? task->getFlow() : nullptr);
    if (flow)
        return flow->isRunning();

    // 判断整个项目
    auto project = Project::current();
    if (!project)
        return false;

    return !(project->isAllPaused() || project->isAllStopped());
}

bool ImageController::Impl::warnProjectRunning() const {
    bool ret = isProjectRunning();
    if(ret) {
        QMessageBox::warning(thiz_, "", tr("Please pause or stop the project when configuring"));
    }
    return ret;
}

void ImageController::Impl::onRoiChanged(std::weak_ptr<Roi> wRoi, const boost::any &src) {
    // 仅响应用户编辑
    if (src.type() == typeid(Widget::UpdateSource)
        && boost::any_cast<Widget::UpdateSource>(src) == Widget::kFromConfigRois) {
        LOG_TRACE("UpdateSource = {}", (int)boost::any_cast<Widget::UpdateSource>(src));
        auto roi = wRoi.lock();
        if (roi && roi->isExtByAttitude_) {
            auto widget = roi->widget_.lock();
            if (widget) {
                widget->updateRoi0(roi);
            }
        }
    }
}

void ImageController::Impl::updateImageInfoWidget() {
    if (!thiz_->ui->layerInfoButton->isChecked()) {
        // 销毁窗口
        PTW;
        if (this->imageInfoWidget_ != nullptr) {
            delete this->imageInfoWidget_;
            this->imageInfoWidget_ = nullptr;
        }
    }
    else {
        PTW;
        // 创建一个非模态窗口，用于显示图像信息，
        // 窗口有一个标题栏，比正常窗口的标题栏要小一些

        if (this->imageInfoWidget_ == nullptr) {
            this->imageInfoWidget_ = new ImageInfoWidget(thiz_);
            // 设置窗口关闭时的回调
            QObject::connect(this->imageInfoWidget_, &ImageInfoWidget::destroyed, [this]() {
                PTW;
                this->imageInfoWidget_ = nullptr;
                thiz_->ui->layerInfoButton->setChecked(false);
            });


            this->imageInfoWidget_->setWindowFlags(Qt::Tool);
            // 获取layerInfoButton左下角的位置
            QPoint pos = { thiz_->width(), 0 };
            LOG_INFO("pos = {}", pos);
            pos = thiz_->mapToGlobal(pos);
            LOG_INFO("pos = {}", pos);

            this->imageInfoWidget_->move(pos);
            LOG_INFO("pos = {}", pos);
            this->imageInfoWidget_->show();
            this->imageInfoWidget_->activateWindow();

            // 获取避障区域
            QPoint targetPos = thiz_->getAvoidanceZone(this->imageInfoWidget_);
            qMoveTo(this->imageInfoWidget_, targetPos, 200, true);
        }

    }
}

// 获取图片显示子窗口位置
QPoint ImageController::Impl::imageViewerPos() {
    QPoint pos = thiz_->ui->imageViewer->mapTo(thiz_, QPoint(0, 0));
    return pos;
}

double ImageController::Impl::adjustZoom(double zoom, const QSizeF& imageSize) {
    // 缩小
    if (zoom < fZoomMinValue_)
        return fZoomMinValue_;

    // 放大
    double width = imageSize.width() / zoom;
    double height = imageSize.height() / zoom;
    // 避免放到显示区域，以致图像极端小
    if (imageSize.width() > 0 && imageSize.height() > 0) {
        if (width <= height && width < ZOOM_MIN_PIXEL) {
            zoom = imageSize.width() / ZOOM_MIN_PIXEL;
        }
        else if (height <= width && height < ZOOM_MIN_PIXEL) {
            zoom = imageSize.height() / ZOOM_MIN_PIXEL;
        }
    }
    return zoom;
}

// 启用3d显示窗口
void ImageController::Impl::setupPclViewer() {
    if (this->pclViewer_ == nullptr) {
        this->pclViewer_ = PointCloudViewer::newPointCloudViewer(thiz_->ui->pclViewerContainer);
        if (this->pclViewer_ != nullptr) {
            this->pclViewer_->setObjectName("pclViewer");
            QLayout *layout = thiz_->ui->pclViewerContainer->layout();
            if (layout)
                layout->addWidget(this->pclViewer_);

            connect(this->pclViewer_, &PointCloudViewer::snapViewPlain, this->pclViewer_, [=](cv::ColormapTypes colorMapType) {
                auto image = this->image_.lock();
                if (image) {
                    auto pointCloud = image->pointCloud_.get();
                    if (pointCloud) {
                        this->selectViewers(true, true);
                        cv::Mat mat = this->pclViewer_->getViewPlaneImage(*pointCloud, colorMapType);
                        image->image_ = mat;
                        thiz_->setImage(image);
                    }
                }
            });
        }
    }
}

// 选择显示窗口
void ImageController::selectViewers(bool selectPclViewer, bool selectImageViewer) {
    impl_->selectViewers(selectPclViewer, selectImageViewer);
}

void ImageController::Impl::selectViewers(bool selectPclViewer, bool selectImageViewer) {
    bool oldSelectPclViewer = !thiz_->ui->pclViewerContainer->isHidden();
    bool oldSelectImageViewer = !thiz_->ui->imageViewer->isHidden();

    if (oldSelectPclViewer != selectPclViewer) {
        if (selectPclViewer) {
            setupPclViewer();
            thiz_->ui->pclViewerContainer->show();
        }
        else
            thiz_->ui->pclViewerContainer->hide();
    }

    if (oldSelectImageViewer != selectImageViewer) {
        if (selectImageViewer)
            thiz_->ui->imageViewer->show();
        else
            thiz_->ui->imageViewer->hide();
    }

    if (oldSelectPclViewer != selectPclViewer || oldSelectImageViewer != selectImageViewer) {
        // 2d 3d都显示时，平均分配控件
        if (selectPclViewer && selectImageViewer) {
            QList<int> sizes{ INT_MAX, INT_MAX };
            thiz_->ui->splitter->setSizes(sizes);
        }
        if (selectPclViewer && this->pclViewer_) {
            this->pclViewer_->render();
        }
    }
}


// 显示网格线
void ImageController::setCrossLines(int lineCount) {
    impl_->showCrossLine_ = (lineCount >= 0 ? lineCount : 0);
    impl_->layerManager_->update();
}

// 获取网格线数量
int ImageController::crossLine() const {
    return impl_->showCrossLine_;
}

// 获取不显示层
VStrSet ImageController::hiddenLayers() const {
    return impl_->layerManager_->hiddenLayers_;
}

void ImageController::setZoomMinValue(double zoomMinValue)
{
    impl_->fZoomMinValue_ = zoomMinValue;
}
