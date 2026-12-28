#include "artwork.hpp"
#include "components/widgets.hpp"
#include "game_list.hpp"
#include "library_window.hpp"
#include "ui.hpp"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSlider>
#include <QVBoxLayout>

void LibraryWindow::ChooseCover()
{
    const auto* game = Current();
    if (!game)
    {
        return;
    }
    const auto id = QString::fromStdString(game->id);
    const auto path = CoverPath(directory_, id);
    auto image = ReadCover(path);
    auto crop = settings_.value("crop/" + id).toMap();
    bool replacing = false;

    QDialog editor(this);
    editor.setObjectName("coverEditor");
    editor.setWindowTitle(Ui("更换或裁剪封面", "Change or crop cover", "表紙の変更・切り抜き"));
    QVBoxLayout layout(&editor);
    QLabel preview;
    preview.setFixedSize(384, 288);
    preview.setAlignment(Qt::AlignCenter);
    layout.addWidget(&preview, 0, Qt::AlignCenter);
    QFormLayout fields;
    QComboBox ratio;
    ratio.setObjectName("aspect");
    QStringList aspects;
    aspects << "3:4" << "2:3" << "1:1" << "16:9";
    for (const auto& aspect : aspects)
    {
        ratio.addItem(aspect, aspect);
    }
    ratio.addItem(Ui("原始比例", "Original", "元の比率"), "original");
    ratio.setCurrentIndex(qMax(0, ratio.findData(crop.value("ratio"))));
    fields.addRow(Ui("比例", "Aspect", "縦横比"), &ratio);
    auto slider = [&](const char* key, const char* label, int minimum, int maximum, int value)
    {
        auto* bar = new QSlider(Qt::Horizontal);
        bar->setObjectName(key);
        bar->setAccessibleName(label);
        bar->setRange(minimum, maximum);
        bar->setValue(crop.value(key, value).toInt());
        fields.addRow(label, bar);
        return bar;
    };
    auto* zoom = slider("zoom", Ui("缩放", "Zoom", "拡大"), 100, 400, 100);
    auto* x = slider("x", Ui("左右", "Horizontal", "左右"), 0, 100, 50);
    auto* y = slider("y", Ui("上下", "Vertical", "上下"), 0, 100, 50);
    layout.addLayout(&fields);
    auto* scale = desktop::Label({});
    fields.addRow(Ui("取景尺寸", "Crop size", "切り抜きサイズ"), scale);
    auto render = [&]
    {
        crop["ratio"] = ratio.currentData();
        crop["zoom"] = zoom->value();
        crop["x"] = x->value();
        crop["y"] = y->value();
        const auto frame = CropCover(image, crop);
        scale->setText(
            QString("%1%   ·   %2 × %3 px").arg(zoom->value()).arg(frame.width()).arg(frame.height()));
        x->setEnabled(frame.width() < image.width());
        y->setEnabled(frame.height() < image.height());
        preview.setPixmap(
            QPixmap::fromImage(frame).scaled(preview.size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
    };
    connect(&ratio, &QComboBox::currentIndexChanged, &editor, render);
    QList<QSlider*> controls;
    controls << zoom << x << y;
    for (auto* control : controls)
    {
        connect(control, &QSlider::valueChanged, &editor, render);
    }
    auto reset = [&](int aspect)
    {
        ratio.setCurrentIndex(aspect);
        zoom->setValue(100);
        x->setValue(50);
        y->setValue(50);
        render();
    };
    auto choose = [&]
    {
        const auto source = QFileDialog::getOpenFileName(&editor, editor.windowTitle(), QString(),
                                                         Ui("图片 (*.png *.jpg *.jpeg *.webp)",
                                                            "Images (*.png *.jpg *.jpeg *.webp)",
                                                            "画像 (*.png *.jpg *.jpeg *.webp)"));
        if (source.isEmpty())
        {
            return;
        }
        auto next = ReadCover(source);
        if (next.isNull())
        {
            QMessageBox::warning(&editor, brandName,
                                 Ui("无法读取图片，请检查格式与大小。", "Check the image format and size.",
                                    "画像の形式とサイズを確認してください。"));
            return;
        }
        replacing = QFileInfo(source) != QFileInfo(path);
        image = std::move(next);
        reset(0);
    };

    QDialogButtonBox buttons;
    auto* pick =
        buttons.addButton(Ui("选择图片…", "Choose image…", "画像を選択…"), QDialogButtonBox::ActionRole);
    auto* undo = buttons.addButton(Ui("撤销裁剪", "Reset crop", "切り抜き解除"), QDialogButtonBox::ResetRole);
    undo->setObjectName("resetCrop");
    auto* apply = buttons.addButton(Ui("保存", "Save", "保存"), QDialogButtonBox::AcceptRole);
    apply->setDefault(true);
    buttons.addButton(Ui("取消", "Cancel", "キャンセル"), QDialogButtonBox::RejectRole);
    layout.addWidget(&buttons);
    connect(pick, &QPushButton::clicked, &editor, choose);
    connect(undo, &QPushButton::clicked, &editor,
            [&]
            {
                reset(ratio.findData("original"));
            });
    connect(&buttons, &QDialogButtonBox::rejected, &editor, &QDialog::reject);
    connect(&buttons, &QDialogButtonBox::accepted, &editor, &QDialog::accept);
    if (image.isNull())
    {
        choose();
        if (image.isNull())
        {
            return;
        }
    }
    render();
    if (editor.exec() != QDialog::Accepted)
    {
        return;
    }
    const auto current = library_.Show(game->id, game->revision);
    if (const auto* error = std::get_if<atri::Error>(&current))
    {
        Report(*error);
        Refresh();
        return;
    }
    // 调整已有封面只写入取景参数，反复编辑或撤销都不重新编码图片。
    if (!(replacing ? SaveCover(directory_, id, image, crop) : SaveCrop(directory_, id, crop)))
    {
        QMessageBox::warning(this, brandName,
                             Ui("无法保存封面或裁剪设置，请检查档案目录的写入权限。",
                                "Cannot save cover or crop. Check profile write permissions.",
                                "表紙または設定の保存に失敗しました。書き込み権限を確認してください。"));
    }
    items_->viewport()->update();
    ShowDetails();
}
