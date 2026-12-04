#pragma once
#ifndef INC_WIDGET_DIALOG_H_
#define INC_WIDGET_DIALOG_H_

#include "utils/lib_export.h"
#include "types/task.h"
#include "types/widget.h"
#include <memory>
#include <QDialog>
#include <QShowEvent>
#include <QHideEvent>
#include <QCloseEvent>
#include <QToolButton>
#include <QListWidget>
#include <QStatusBar>

namespace Ui {
class WidgetDialog;
}

class EXPORTED WidgetDialog : public QDialog
{
    Q_OBJECT

public:
    explicit WidgetDialog(
        Widget *widget,                                                   // tlVision （非窗口）组件
        const std::function<QWidget *(WidgetDialog *parent, int features)> &newConfig,  // 生成配置区所用的组件
        const std::function<QWidget *(WidgetDialog *parent, int features)> &newContent, // 生成内容区所用的组件
        int features = -1,                                                // WidgetFeatures 组合
        QWidget *parent = nullptr                                         // 父窗口构建
    );
    ~WidgetDialog();

    // 创建一个默认的图像显示内容窗口
    static QWidget *newImageController(WidgetDialog *parent, int features);

    virtual bool acceptDialog();
    virtual void cancelDialog();
    virtual void applyDialog();

    // 获取状态条信息  
    QStatusBar *statusBar();

    // 获取关联的任务  
    std::shared_ptr<Task> getTask();
    // 获取进入配置框之前的原有配置  
    std::string getOldWidgetConfig();

    void resetCustomContent();
signals:
    // 即将销毁
    void aboutToDestroy();

public Q_SLOTS:
    // 不适用QDialog原生的ok,cancel响应函数，以避免按键Enter,Esc触发这些函数
    void reject() override;
    void done(int) override;
    void accept() override;

protected:
    void keyPressEvent(QKeyEvent *) override;
    void closeEvent(QCloseEvent *) override;

    // 在界面线程中运行显示函数
    void displayTaskData(const std::shared_ptr<Image> &image);

private slots:
    void on_loadCfg_clicked();
    void on_saveCfg_clicked();

private:
    Ui::WidgetDialog      *ui;
    Widget                *widget_;
    std::string            oldWidgetConfig_;
    std::weak_ptr<Task>    task_;
    QWidget *customConfig_;  // 自定义的配置区
    QWidget *customContent_; // 自定义的内容区
    //std::list<std::list<std::shared_ptr<Task::Displayer>>::iterator> displayers_;
};


#endif // OPENCV_DIALOG_H
