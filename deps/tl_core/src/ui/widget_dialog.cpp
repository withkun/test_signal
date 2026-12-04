#include "ui/widget_dialog.h"
#include "ui_widget_dialog.h"
#include "utils/log.h"
#include "utils/qt_utils.h"
#include "ui/image_controller.h"
#include <QListWidget>
#include <QStandardItemModel>
#include <QPushButton>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QToolButton>
#include <QFileDialog>
#include <QAction>
#include <QMessageBox>


WidgetDialog::WidgetDialog(Widget *widget,
                           const std::function<QWidget *(WidgetDialog *parent, int features)> &newConfig,
                           const std::function<QWidget *(WidgetDialog *parent, int features)> &newContent,
                           int features,
                           QWidget *parent)
    : QDialog(parent)
    , ui(new Ui::WidgetDialog)
    , widget_(widget)
    , task_(widget_ != nullptr ? widget_->task_ : std::weak_ptr<Task>()) {

    ui->setupUi(this);

    // 保存旧的配置
    oldWidgetConfig_ = widget->saveToJson().dump();

    this->setWindowTitle(QString::fromStdString(widget->customName()));

    const std::string &logoFile = widget->getWidgetFile(widget->logo_);
    this->setWindowIcon(QIcon(QString::fromStdString(logoFile)));

    this->setWindowFlags(Qt::Window | Qt::WindowCloseButtonHint | Qt::WindowMaximizeButtonHint);

    QPushButton *closeButton = ui->dialogButtonBox->button(QDialogButtonBox::Close);
    if (closeButton != nullptr) {
        closeButton->setFocusPolicy(Qt::NoFocus);
        //connect(closeButton, &QPushButton::clicked, this, &WidgetDialog::acceptDialog);
    }

    QPushButton *okButton = ui->dialogButtonBox->button(QDialogButtonBox::Ok);
    if (okButton != nullptr) {
        okButton->setFocusPolicy(Qt::NoFocus);
        //connect(okButton, &QPushButton::clicked, this, &WidgetDialog::acceptDialog);
    }

    QPushButton *cancelButton = ui->dialogButtonBox->button(QDialogButtonBox::Cancel);
    if (cancelButton != nullptr) {
        cancelButton->setFocusPolicy(Qt::NoFocus);
        //connect(cancelButton, &QPushButton::clicked, this, &WidgetDialog::cancelDialog);
    }

    connect(this, &WidgetDialog::finished, [this]() {
        //this->cancelDialog();
        this->deleteLater();
        PTI;
    });

    if (features == -1) {
        features = (int)widget->defaultFeatures();
    }

    // 显示图片选择框
    if ((features & (int)WidgetFeatures::kSelectInputImage) != (int)WidgetFeatures::kNone) {
        this->ui->selectImage->bindToVar(
            widget->selectInputImage_,
            typeGetNames<Image>(),
            {},
            { widget_->varPrefix() },
            "",
            "",
            [](VariantEnum &variantEnum) {
                // 加入一项
                variantEnum.push_front({ "[Previous Task]", tr("[Previous Task]") });
            }
        );

        ui->selectImageWidget->show();
    }
    else {
        ui->selectImageWidget->hide();
    }

    // 替换模板中的 customContent 对象
    customContent_ = nullptr;
    if (newContent) {
        customContent_ = newContent(this, features);
    }
    if (customContent_ != nullptr) {
        QLayout *layout = ui->customContent->layout();
        layout->addWidget(customContent_);
    }
    else {
        delete ui->customContent;
        ui->customContent = nullptr;
    }

    // 替换模板中的 customConfig 对象
    customConfig_ = nullptr;
    if (newConfig) {
        customConfig_ = newConfig(this, features);
    }
    if (customConfig_ != nullptr) {
        //Gets the index of the widget within the layout
        const int index = ui->allConfigLayout->indexOf(ui->customConfig);

        delete ui->customConfig;
        ui->customConfig = customConfig_;

        customConfig_->setObjectName(QString::fromUtf8("customConfig"));

        QSizePolicy sizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        sizePolicy.setHorizontalStretch(0);
        sizePolicy.setVerticalStretch(0);
        sizePolicy.setHeightForWidth(customConfig_->sizePolicy().hasHeightForWidth());
        customConfig_->setSizePolicy(sizePolicy);

        ui->allConfigLayout->insertWidget(index, customConfig_);
    }

#if 1
    // 不显示缩放控件
    this->ui->zoomIndicator->hide();
#else
    // 显示缩放控件
    if((features & (int)WidgetFeatures::kSelectOutputImage) == 0)
        this->ui->zoomIndicator->hide();
    else
        this->ui->zoomIndicator->show();
#endif

    // 绑定相机logo图片
    bindDataToLabelImage(this->ui->labelCameraLogo, &widget->customerLogo_);

    // 绑定缩放值
    bindDataToObject(&this->ui->zoomIndicator->imageSize_, &widget->imageSize_);
    bindDataToObject(&this->ui->zoomIndicator->zoom_, &widget->zoom_);
    bindDataToObject(&this->ui->zoomIndicator->zoomCenter_, &widget->zoomCenter_);

    // 设定变量显示内容
    if (widget != nullptr) {
        int varFeatures = this->ui->varBrowser->getFeatures();
        this->ui->varBrowser->setFeatures(varFeatures | VarTreeBrowser::Features::kFlattenGroup);
        this->ui->varBrowser->setFilter({}, { widget->varPrefix() }, {}, "", "");
    }
}

WidgetDialog::~WidgetDialog() {
    PTD;
    emit this->aboutToDestroy();
    //LOG_WARN("this->ui->imageController = {}", this->ui->imageController);
    //disconnect(this->ui->imageController, &ImageController::aboutToDestroy, this, &WidgetDialog::saveRoi);
    //saveRoi();
    delete customContent_;

    delete ui;
}

// 创建一个默认的图像显示内容窗口
QWidget *WidgetDialog::newImageController(WidgetDialog *parent, int features) {
    ImageController *imageController = new ImageController(parent);
    imageController->setObjectName("imageController");

    //connect(imageController, &QObject::destroyed, [=]() { this->ui->imageController = nullptr; });
    auto task = parent->task_.lock();
    if (task) {
        imageController->setTask(task);
    }

    // 设定图像显示区域
    imageController->setFeatures(features);

    // 绑定缩放值
    bindDataToObject(&imageController->imageSize_, &parent->widget_->imageSize_);
    bindDataToObject(&imageController->zoom_, &parent->widget_->zoom_);
    bindDataToObject(&imageController->zoomCenter_, &parent->widget_->zoomCenter_);

    // 绑定图片
    imageController->bindOutputImage(parent->widget_->selectOutputImage_, false,
                                     [](VariantEnum &variantEnum) {
                                         variantEnum.push_front({ "[Input Image]", tr("[Input Image]") });
                                     });

    imageController->bindOsdLabelVisible(parent->widget_->isOsdLabelVisible_);

    connect(imageController, &ImageController::aboutToDestroy, parent, [=]() {
        // 保存图像区域roi信息到本组件
        auto rois = imageController->saveRois("normal_roi");
        hi_unique_lock(parent->widget_->rois_, [&] {
            parent->widget_->rois_ = rois;
        });
        parent->widget_->rois_.triggerEvent(BindingData::kReset);

        //auto refRois = this->ui->imageController->saveRois("normal_roi", true);
        //parent->widget_->refRois.clear();
        //parent->widget_->refRois.splice(0, 0, refRois);

        auto labelAreas = imageController->saveRois("label_roi");
        parent->widget_->labelAreas_ = labelAreas;
        parent->widget_->labelAreas_.triggerEvent(BindingData::kReset);

        parent->customContent_ = nullptr;

        // 保存工具设置的不显示层
        parent->widget_->hiddenLayers_ = imageController->hiddenLayers();
    });

    return imageController;
}


void WidgetDialog::reject() {
    // 对话框的 reject “取消关闭”事件
    try {
        cancelDialog();
        QDialog::reject();
    }
    catch (const Result &result) {
        if (!result) {
            QMessageBox::critical(this, "", QString::fromStdString(result.message_));
        }
    }
}

void WidgetDialog::done(int x) {
    QDialog::done(x);
}
void WidgetDialog::accept() {
    try {
        if (acceptDialog()) {
            QDialog::accept();
        }
    }
    catch (const Result &result) {
        if (!result) {
            QMessageBox::critical(this, "", QString::fromStdString(result.message_));
        }
    }
}


bool WidgetDialog::acceptDialog() {
    QMetaObject::invokeMethod(ui->customConfig, "acceptDialog");
    // 增加对customConfig执行完acceptDialog后状态判断
    auto acceptResult = ui->customConfig->property("acceptDialogResult");
    if (acceptResult.isValid() && !acceptResult.toBool()) {
        return false;
    }


    QMetaObject::invokeMethod(ui->customContent, "acceptDialog");
    delete customContent_;
    customContent_ = nullptr;

    return true;
}

void WidgetDialog::applyDialog() {
    QMetaObject::invokeMethod(ui->customConfig, "acceptDialog");
    QMetaObject::invokeMethod(ui->customContent, "acceptDialog");
    const std::string &newWidgetConfig = widget_->saveToJson().dump();
    oldWidgetConfig_ = newWidgetConfig;
}

void WidgetDialog::cancelDialog() {
    auto preventByConfigChanged = [this] {
        LOG_INFO("{} {} {} {} {}",
            parentWidget(),
            (parentWidget() && parentWidget()->isVisible()),
            (parentWidget() && parentWidget()->isWindow()),
            (parentWidget() && parentWidget()->isHidden()),
            (parentWidget() && parentWidget()->isActiveWindow()));

        if (!parentWidget() || !parentWidget()->isVisible()) {
            return false;
        }

        // 比较新旧的配置
        std::string newWidgetConfig = widget_->saveToJson().dump();
        if (newWidgetConfig == oldWidgetConfig_) {
            // 配置未发生改变，直接退出
            return false;
        }

        QMessageBox::StandardButton resBtn = QMessageBox::question(this,
            QString::fromStdString(widget_->customName()),
            tr("Discard current settings and close?"),
            QMessageBox::StandardButton::Discard | QMessageBox::StandardButton::Cancel,
            QMessageBox::StandardButton::Cancel);

        if (resBtn == QMessageBox::StandardButton::Discard) {
            return false;
        }

        return true;
    };

    if (preventByConfigChanged())
        throw Result::success();

    QMetaObject::invokeMethod(ui->customContent, "cancelDialog");
    QMetaObject::invokeMethod(ui->customConfig, "cancelDialog");

    delete customContent_;
    customContent_ = nullptr;

    // 恢复widget数据
    try {
        const std::string &newWidgetConfig = widget_->saveToJson().dump();
        if (newWidgetConfig != oldWidgetConfig_) {
            const nlohmann::json &json = nlohmann::json::parse(oldWidgetConfig_);
            widget_->loadFromJson(json);
        }
    }
    catch (nlohmann::json::parse_error &ex) {
        LOG_ERROR("parse widget config error: {}", ex.what());
    }
}

// 获取状态条信息
QStatusBar *WidgetDialog::statusBar() {
    return ui->statusBar;
}

// 获取关联的任务
std::shared_ptr<Task> WidgetDialog::getTask() {
    return task_.lock();
}

// 获取进入配置框之前的原有配置
std::string WidgetDialog::getOldWidgetConfig() {
    return oldWidgetConfig_;
}

void WidgetDialog::resetCustomContent()
{
    customContent_ = nullptr;
}

void WidgetDialog::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Enter
        || event->key() == Qt::Key_Return
        || event->key() == Qt::Key_Escape)
        return;
    QDialog::keyPressEvent(event);
}


void WidgetDialog::closeEvent(QCloseEvent *event) {
    event->ignore();

    QMetaObject::invokeMethod(ui->customConfig, "closeDialog");
    this->reject();
}


void WidgetDialog::on_loadCfg_clicked() {
    Result result;
    if (widget_ != nullptr) {
        result = widget_->importFromFile("");
    }

    if (!result.empty() && !result) {
        QMessageBox::critical(this, tr("Failed to load configuration!"), QString::fromStdString(result.message_));
    }
}

void WidgetDialog::on_saveCfg_clicked() {
    Result result;
    if (widget_ != nullptr) {
        result = widget_->exportToFile("");
    }

    if (!result.empty() && !result) {
        QMessageBox::critical(this, tr("Failed to save configuration!"), QString::fromStdString(result.message_));
    }
}
