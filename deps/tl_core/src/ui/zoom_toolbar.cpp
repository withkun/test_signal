#include "ui/zoom_toolbar.h"
#include "ui_zoom_toolbar.h"
#include <QPainter>
#include <QStyleOption>

ZoomToolbar::ZoomToolbar(QWidget *parent) :
    QWidget(parent),
    ui(new Ui::ZoomToolbar)
{
    ui->setupUi(this);

    QMenu *menu = new QMenu(this);

    QAction *actionSaveImageOnly = menu->addAction(tr("Save image only"));
    connect(actionSaveImageOnly, &QAction::triggered, [=] {
        emit ui->saveButton->clicked(false);
    });

    QAction *actionSaveImageWithRoiOsd = menu->addAction(tr("Save image and ROI/OSD"));
    connect(actionSaveImageWithRoiOsd, &QAction::triggered, [=] {
        emit ui->saveButton->clicked(true);
    });

    ui->saveButton->setMenu(menu);
    ui->saveButton->setPopupMode(QToolButton::InstantPopup);

}

ZoomToolbar::~ZoomToolbar()
{
    delete ui;
}


void ZoomToolbar::paintEvent(QPaintEvent *event) {
    (void)event;
    QPainter qp(this);
    QStyleOption opt;
    opt.initFrom(this);
    style()->drawPrimitive(QStyle::PE_Widget, &opt, &qp, this);
}
