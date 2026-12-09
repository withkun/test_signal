#include "ui/roi.h"
#include "ui/roi/roi_freedraw.h"
#include "ui/roi/roi_rectangle.h"
#include "ui/roi/roi_ellipse.h"
#include "ui/roi/roi_circle.h"
#include "ui/roi/roi_line.h"
#include "ui/roi/roi_fullimage.h"
#include "ui/roi/roi_label_area.h"
#include "ui/layer_manager.h"
#include "ui/image_controller.h"
#include "ui/var_tree_browser.h"
#include "utils/any_pro.h"
#include "types/task.h"
#include "app/task_runtime.h"

#include <QPixmap>
#include <QKeyEvent>
#include <QStyleOption>
#include <QMenu>
#include <QWidgetAction>


namespace {
// ============================================================================
// 文本编辑框: 回车 / 失焦提交文本, ESC 取消, 完成后自毁.
// 替代原 promise::listenEvents(edit, KeyPress, ..., FocusOut, ...) 的事件监听.
// ============================================================================
class RoiTextEdit : public QLineEdit {
public:
    explicit RoiTextEdit(QWidget *parent) : QLineEdit(parent) {}

    // 提交回调: 对应原 saveText 闭包
    void setCommitHandler(std::function<void()> handler) {
        onCommit_ = std::move(handler);
    }

    // 结束回调: 无论提交还是取消都会调用(对应原调用方 .finally(clearFocus))
    void setFinishHandler(std::function<void()> handler) {
        onFinish_ = std::move(handler);
    }

protected:
    // 按键: ESC 取消, Enter/Return 提交(对应原 QEvent::KeyPress 分支)
    void keyPressEvent(QKeyEvent *event) override {
        if (event->key() == Qt::Key_Escape) {
            finish(false);   // 取消: 不保存, 直接结束
            return;
        }
        if (event->key() == Qt::Key_Enter || event->key() == Qt::Key_Return) {
            finish(true);    // 提交: 保存文本后结束
            return;
        }
        QLineEdit::keyPressEvent(event);
    }

    // 失去焦点: 提交(对应原 QEvent::FocusOut 分支)
    void focusOutEvent(QFocusEvent *event) override {
        QLineEdit::focusOutEvent(event);
        finish(true);
    }

private:
    // 结束编辑: 提交则保存, 随后通知结束并销毁(对应原 .then(edit->deleteLater))
    void finish(bool commit) {
        if (finished_) return;                 // 防止 Enter 与 FocusOut 重复触发
        finished_ = true;
        if (commit && onCommit_)
            onCommit_();
        if (onFinish_)
            onFinish_();                       // 对应原调用方 .finally(clearFocus)
        deleteLater();
    }

    std::function<void()> onCommit_;
    std::function<void()> onFinish_;
    bool finished_ = false;
};
} // namespace

UiRoi::UiRoi(std::shared_ptr<Roi> data)
    : UiLayerTool(data)
    , roiType_((!data) ? "" : data->roiType_) {
}


UiRoi::UiRoi(const std::string &roiType, std::shared_ptr<Roi> data)
    : UiLayerTool(data)
    , roiType_((!roiType.empty() || !data) ? roiType : data->roiType_) {
}

UiRoi::~UiRoi() {
}

#define kStraightRectangle kLine + 1
const std::vector<RoiFactory> &UiRoi::getRoiFactory() {
    static const std::vector<RoiFactory> s_roiFactorys = {
        { "full_image", QObject::tr("FullImage"), ":/icons/select_full.png",
            []() { return std::make_shared<RoiFullImage>(); },
            [](const std::shared_ptr<Roi> &roi) { return std::dynamic_pointer_cast<UiRoi>(std::make_shared<UiRoiFullImage>(roi)); }
        },
        { "rectangle", QObject::tr("Rectangle"), ":/icons/roi_rotate_rect.png",
            []() { return std::make_shared<RoiRectangle>("rectangle"); },
            [](const std::shared_ptr<Roi> &roi) { return std::dynamic_pointer_cast<UiRoi>(std::make_shared<UiRoiRectangle>("rectangle", roi)); }
        },
        { "straight_rectangle", QObject::tr("StraightRectangle"), ":/icons/roi_rectangle.png",
            []() { return std::make_shared<RoiRectangle>("straight_rectangle"); },
            [](const std::shared_ptr<Roi> &roi) { return std::dynamic_pointer_cast<UiRoi>(std::make_shared<UiRoiRectangle>("straight_rectangle", roi)); }
        },
        { "circle", QObject::tr("Circle"), ":/icons/roi_circle.png",
            []() { return std::make_shared<RoiCircle>(); },
            [](const std::shared_ptr<Roi> &roi) { return std::dynamic_pointer_cast<UiRoi>(std::make_shared<UiRoiCircle>(roi)); }
        },
        { "ellipse", QObject::tr("Ellipse"), ":/icons/roi_ellipse.png",
            []() { return std::make_shared<RoiEllipse>(); },
            [](const std::shared_ptr<Roi> &roi) { return std::dynamic_pointer_cast<UiRoi>(std::make_shared<UiRoiEllipse>(roi)); }
        },
        { // freedraw 封闭连接线(同polygon, 兼容性保留)
            "freedraw", QObject::tr("FreeDraw"), ":/icons/roi_polygon.png",
            []() { return std::make_shared<RoiFreeDraw>("polygon"); },
            [](const std::shared_ptr<Roi> &roi) { return std::dynamic_pointer_cast<UiRoi>(std::make_shared<UiRoiFreeDraw>("polygon", roi)); }
        },
        { "polygon", QObject::tr("Polygon"), ":/icons/roi_polygon.png",
            []() { return std::make_shared<RoiFreeDraw>("polygon"); },
            [](const std::shared_ptr<Roi> &roi) { return std::dynamic_pointer_cast<UiRoi>(std::make_shared<UiRoiFreeDraw>("polygon", roi)); }
        },
        { "polyline", QObject::tr("Polyline"), ":/icons/roi_polyline.png",
            []() { return std::make_shared<RoiFreeDraw>("polyline"); },
            [](const std::shared_ptr<Roi> &roi) { return std::dynamic_pointer_cast<UiRoi>(std::make_shared<UiRoiFreeDraw>("polyline", roi)); }
        },
        { "line", QObject::tr("Line"), ":/icons/roi_line.png",
            []() { return std::make_shared<RoiLine>(); },
            [](const std::shared_ptr<Roi> &roi) { return std::dynamic_pointer_cast<UiRoi>(std::make_shared<UiRoiLine>(roi)); }
        },
        { "label_area", QObject::tr("LabelArea"), ":/icons/roi_labelarea.png",
            []() { return std::make_shared<RoiLabelArea>(); },
            [](const std::shared_ptr<Roi> &roi) { return std::dynamic_pointer_cast<UiRoi>(std::make_shared<UiRoiLabelArea>(roi)); }
        }
    };

    return s_roiFactorys;
}

const RoiFactory *UiRoi::getRoiFactory(Roi::RoiType roiType) {
    return getRoiFactory(Roi::roiTypeName(roiType));
}

const RoiFactory *UiRoi::getRoiFactory(const std::string &roiType) {
    const std::vector<RoiFactory> &roiFactories = UiRoi::getRoiFactory();
    for (const RoiFactory &roiFactory : roiFactories) {
        if (roiFactory.roiType_ == roiType)
            return &roiFactory;
    }
    return nullptr;
}


// 获取圈定范围区域的构建器
const std::vector<RoiFactory> &UiRoi::getRoiRangeFactory() {
    static const std::vector<RoiFactory> s_roiFactorys = {
        *getRoiFactory("rectangle"),
        *getRoiFactory("straight_rectangle"),
        *getRoiFactory("circle"),
        *getRoiFactory("ellipse"),
        *getRoiFactory("polygon"),
        *getRoiFactory("polyline"),
        *getRoiFactory("line"),
    };
    return s_roiFactorys;
}

// 获取标签区域的构建器
const std::vector<RoiFactory> &UiRoi::getRoiLabelFactory() {
    static const std::vector<RoiFactory> s_roiFactorys = {
        *getRoiFactory("label_area"),
    };
    return s_roiFactorys;
}

std::shared_ptr<UiRoi> UiRoi::newInstanceBy(const std::shared_ptr<LayerManager> &layerManager,
                                            const RoiFactory &roiFactory,
                                            const std::shared_ptr<LayerTool> &roi,
                                            const std::string &layerName,
                                            bool isRefRoi,
                                            bool isReadonly) {
    std::shared_ptr<UiRoi> uiRoi = roiFactory.createRoi_(std::dynamic_pointer_cast<Roi>(roi));
    uiRoi->layerName_ = layerName;
    uiRoi->data_->isRef_ = isRefRoi;
    uiRoi->isReadonly_ = isReadonly;
    uiRoi->setLayerManager(layerManager);

    // 强制层设为显示(即使该层已经隐藏)
    //layerManager->hiddenLayers_.remove(layerName); // 移到用户界面添加时才显示

    return uiRoi;
}

std::shared_ptr<UiRoi> UiRoi::newInstance(const std::shared_ptr<LayerManager> &layerManager,
                                          const std::string &roiType,
                                          const std::shared_ptr<LayerTool> &roi,
                                          const std::string &layerName,
                                          bool isRefRoi,
                                          bool isReadonly) {
    const RoiFactory *roiFactory = UiRoi::getRoiFactory(roiType);
    if (roiFactory != nullptr)
        return newInstanceBy(layerManager, *roiFactory, roi, layerName, isRefRoi, isReadonly);
    return nullptr;
}

/* ==================== 事件分发总入口 ==================== */
bool UiRoi::handleEvent(QEvent *event) {
    switch (run_mode_) {
        case RunMode::Init:
            return handleInitEvents(event);
        case RunMode::Edit:
            return handleEditEvents(event);
        default:
            return false;
    }
}

void UiRoi::cancelInitialize() {
    this->cancelInit();
}

// ============================================================================
// runContextMenu: 弹出右键菜单并执行用户选择的菜单项.
//
// 原始实现（promise 版）的处理链:
//   promise::delay(0).then(...) 建菜单
//     └ 内部 newPromise: 定义 addMenu 注册各菜单项动作到 getPromises,
//        并 connect(action, triggered) -> defer.resolve(index)；
//        build 删除 / 编辑文本 / 设颜色 / 自动配色 / 层信息 五项菜单,
//        再调用 onMenuCreated 交由子类定制；
//        raceAndReject(defer 的 promise, waitEvent(menu, Hide)) —— 选中或关闭谁先到；
//     .then(index): 按选中下标执行 (*getPromises)[index]()；
//     .always(...): runWorkaroundMaskCursor(ArrowCursor) 刷新光标.
//   最后 menu->exec(QCursor::pos()) 模态阻塞, menu->deleteLater().
//
// 重构要点:
//   promise::delay(0)      -> QTimer::singleShot(0, this, ...) 延后一拍, 避免嵌套事件循环
//   触发下标记录 + race    -> QMenu::exec() 同步阻塞: 返回即代表已选择或已关闭
//   waitEvent(menu, Hide)  -> exec() 返回 nullptr 即对应「未选择」(-1)
//   .always                -> exec() 之后直接调用 runWorkaroundMaskCursor
// ============================================================================
void UiRoi::runContextMenu(const QPointF &mousePos, const std::function<void(QMenu *, const FnAddMenu &)> &onMenuCreated) {
    // 延后一拍再弹菜单, 避免在当前鼠标事件分发中起嵌套事件循环.
    // 以 this 作为 QTimer 上下文, 在对象销毁时该回调自动取消.
    QTimer::singleShot(0, this, [this, mousePos, onMenuCreated]() {
        const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
        const ImageController *imageController = layerManager->imageController();
        const std::shared_ptr<Roi> data = std::dynamic_pointer_cast<Roi>(this->data_);

        QMenu *menu = new QMenu(this->widget());
        menu->setLayoutDirection(Qt::LeftToRight);

        // 菜单项动作表(按注册顺序保存每项对应的待执行动作)
        auto getActions = std::make_shared<std::vector<std::function<void()>>>();
        // 被触发的菜单项下标; -1 表示未选择(对应原 defer.resolve(-1))
        auto chosenIndex = std::make_shared<int>(-1);

        // 注册菜单项: 追加动作 + 记录被触发时的下标
        FnAddMenu addMenu = [getActions, chosenIndex](QAction *action, const std::function<void()> &getAction) {
            int index = (int)getActions->size();
            getActions->push_back(getAction);
            QObject::connect(action, &QAction::triggered, action, [chosenIndex, index]() {
                *chosenIndex = index;
            });
        };

        // 1. 删除菜单处理
        QAction *actionRemove = menu->addAction(QIcon(QPixmap(":/icons/remove.png")), QObject::tr("Remove the ROI"));
        actionRemove->setObjectName("actionRemove");
        addMenu(actionRemove, [this, layerManager, data]() {
            int res = QMessageBox::question(this->widget(), "", QObject::tr("Remove the ROI (%1)?")
                                            .arg(QString::fromStdString(data->text_)));
            if (res == QMessageBox::Yes) {
                auto onScopeExit = layerManager->layerTools().scopedTriggerSource(Widget::kFromConfigRois);
                layerManager->remove(this);
            }
        });

        // 2. 编辑文本菜单处理
        QAction *actionEditRoiText = menu->addAction(QIcon(QPixmap(":/icons/label.png")), QObject::tr("Edit ROI text"));
        actionEditRoiText->setObjectName("actionEditRoiText");
        addMenu(actionEditRoiText, [this, layerManager, mousePos]() {
            // 进入文字编辑模式
            layerManager->setFocusedLayerTool(this);
            this->runModifyText(mousePos);
            layerManager->setFocusedLayerTool(nullptr);
        });

        // 3. 修改颜色
        QAction *actionSetColor = menu->addAction(QIcon(QPixmap(":/icons/color.png")), QObject::tr("Set color"));
        actionSetColor->setObjectName("actionSetColor");
        addMenu(actionSetColor, [this, mousePos]() {
            // 进入取色对话框
            this->runSetColor(mousePos, 0);
        });

        // 4. 自动分配颜色
        QAction *actionSetAutoColor = menu->addAction(QIcon(QPixmap(":/icons/color.png")), QObject::tr("Auto allocate color"));
        actionSetAutoColor->setObjectName("actionSetAutoColor");
        addMenu(actionSetAutoColor, [this]() {
            this->setAutoColor(0);
        });

        // 5. 显示隐藏区域信息窗口
        QAction *actionToggleLayerInfo = menu->addAction(QIcon(QPixmap(":/icons/layer_info.png")), QObject::tr("show / hide layer information window"));
        actionToggleLayerInfo->setObjectName("actionToggleLayerInfo");
        addMenu(actionToggleLayerInfo, [this, layerManager, imageController]() {
            QToolButton *layerInfoButton = imageController->findChild<QToolButton *>("layerInfoButton");
            if (layerInfoButton) {
                layerInfoButton->toggle();
                emit layerManager->moveLayer(this);
            }
        });

        // 6. 继承者定制菜单
        if (onMenuCreated) {
            onMenuCreated(menu, addMenu);
        }

        // 模态弹出菜单: 阻塞直到某项被选中或菜单关闭
        menu->exec(QCursor::pos());
        menu->deleteLater();

        // 执行被选中的菜单项(对应原 .then(index) 分支; 未选择时 index == -1)
        const int index = *chosenIndex;
        if (index >= 0 && index < (int)getActions->size()) {
            (*getActions)[index]();
        } else {
            PTD;
        }

        // 复位光标: 解决Qt菜单关闭后光标残留问题
        runWorkaroundMaskCursor(Qt::ArrowCursor);
    });
}

// ==================================================
// 接口2: 文本编辑功能
// 原始逻辑对齐点:
// 1. 弹出QLineEdit编辑框, 定位到鼠标/ROI位置
// 2. 初始化为当前ROI文本并全选
// 3. 回车/失去焦点确认修改, 更新ROI文本并通知刷新
// 4. ESC取消修改, 不更新数据
// 5. 编辑框自动生命周期管理, 无内存泄漏
// ==================================================
void UiRoi::runModifyText(const QPointF &mousePos) {
    if (data_->isRef_ || isReadonly_) return;

    // 新建编辑框
    auto *edit = new RoiTextEdit(this->widget());
    std::shared_ptr<Roi> roi = std::dynamic_pointer_cast<Roi>(this->data_);

    edit->setText(QString::fromStdString(roi->text_));

    edit->resize(150, 28);
    const QSize &size = edit->size();
    QPointF pos = { mousePos.x() - size.width() / 2,
                    mousePos.y() - size.height() / 2 };

    edit->move(pos.toPoint());
    edit->setFocus();
    edit->show();

    // 保存编辑结果
    const auto saveText = [=]() {
        auto onScopeExit = roi->text_.scopedTriggerSource(Widget::kFromConfigRois);
        roi->text_ = edit->text().toStdString();
    };
    edit->setCommitHandler(saveText);

    // 编辑结束(回车/失焦提交 或 ESC 取消)后清理焦点.
    // 对应原调用方 runModifyText(...).finally(clearFocus) 的语义.
    edit->setFinishHandler([this]() {
        const std::shared_ptr<LayerManager> layerManager = layerManager_.lock();
        layerManager->setFocusedLayerTool(nullptr);
    });

    // 回车 / 失焦提交, ESC 取消, 完成后自毁(对应原 listenEvents 的两个事件分支 + then(deleteLater))
}

std::shared_ptr<Roi> UiRoi::getData() const {
    return std::dynamic_pointer_cast<Roi>(data_);
}

// 绑定到姿态变量
void UiRoi::newRelativeVarBrowser(QMenu *menuRelativeTo) {
    const std::shared_ptr<Widget> &widget = getRelativeWidget(this->widget());
    if (!widget) return;

    std::vector<std::string> excludeVariablePrefix;
    if (widget) excludeVariablePrefix.push_back(widget->varPrefix());

    VarTreeBrowser *varTreeBrowser = VarTreeBrowser::bindToVars(
        menuRelativeTo,
        *widget->roiAttitudes_,
        QObject::tr("Bind To Variables"),
        typeGetNames<Attitude>(),
        {},
        excludeVariablePrefix // 不显示本组件的变量
    );
}