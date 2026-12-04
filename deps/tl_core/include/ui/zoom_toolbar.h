#ifndef INC_ZOOM_TOOLBAR_H_
#define INC_ZOOM_TOOLBAR_H_
#pragma once

#include "utils/lib_export.h"
#include <QWidget>

namespace Ui {
class ZoomToolbar;
}

class EXPORTED ZoomToolbar : public QWidget
{
    Q_OBJECT

public:
    explicit ZoomToolbar(QWidget *parent = nullptr);
    ~ZoomToolbar();

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    friend class ImageController;
    Ui::ZoomToolbar *ui;
};

#endif // INC_ZOOM_TOOLBAR_H_
