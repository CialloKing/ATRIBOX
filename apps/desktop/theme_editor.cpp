#include "components/widgets.hpp"
#include "theme.hpp"
#include "ui.hpp"

#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QSaveFile>
#include <array>

namespace
{
QColor CoverAccent(const QImage& cover)
{
    if (cover.isNull())
    {
        return QColor();
    }
    // 合并相近像素，按覆盖面积和色彩鲜明程度选色，避免透明留白或单个亮点主导。
    const auto size = cover.size().scaled(64, 64, Qt::KeepAspectRatio).expandedTo(QSize(1, 1));
    const auto sample = cover.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    struct Bucket
    {
        int weight = 0;
        int red = 0;
        int green = 0;
        int blue = 0;
        int score = 0;
    };
    std::array<Bucket, 512> buckets;
    const Bucket* best = nullptr;
    for (int y = 0; y < sample.height(); ++y)
    {
        for (int x = 0; x < sample.width(); ++x)
        {
            const auto color = sample.pixelColor(x, y);
            const int weight = color.alpha();
            if (!weight)
            {
                continue;
            }
            auto& bucket = buckets[(color.red() / 32) * 64 + (color.green() / 32) * 8 + color.blue() / 32];
            bucket.weight += weight;
            bucket.red += weight * color.red();
            bucket.green += weight * color.green();
            bucket.blue += weight * color.blue();
            bucket.score += weight * (64 + color.hsvSaturation());
            if (!best || bucket.score > best->score)
            {
                best = &bucket;
            }
        }
    }
    if (!best)
    {
        return QColor();
    }
    return QColor(best->red / best->weight, best->green / best->weight, best->blue / best->weight);
}
} // namespace

bool EditTheme(QWidget& parent, CustomTheme& theme, const QImage& cover)
{
    QDialog editor(&parent);
    editor.setWindowTitle(Ui("自定义主题", "Custom theme", "カスタムテーマ"));
    QVBoxLayout layout(&editor);
    layout.setContentsMargins(20, 20, 20, 20);
    layout.setSpacing(12);
    QFormLayout fields;
    QComboBox background;
    background.addItem(Ui("浅色", "Light", "ライト"));
    background.addItem(Ui("深色", "Dark", "ダーク"));
    fields.addRow(Ui("底色", "Background", "背景"), &background);
    QHBoxLayout colors;
    QLineEdit rgb;
    rgb.setObjectName("accent");
    rgb.setPlaceholderText("#RRGGBB");
    rgb.setValidator(new QRegularExpressionValidator(QRegularExpression("#[0-9a-fA-F]{6}"), &rgb));
    rgb.setAccessibleName(Ui("强调色", "Accent", "アクセント"));
    colors.addWidget(&rgb);
    QPushButton pick(Ui("选色…", "Choose…", "色を選択…"));
    colors.addWidget(&pick);
    fields.addRow(rgb.accessibleName(), &colors);
    layout.addLayout(&fields);
    const auto sampled = CoverAccent(cover);
    QPushButton sample(Ui("从当前作品封面取色", "Use current cover color", "選択中の表紙から色を抽出"));
    sample.setObjectName("sampleCover");
    sample.setEnabled(sampled.isValid());
    if (!sampled.isValid())
    {
        sample.setText(Ui("没有可取色的封面", "No cover available", "抽出できる表紙がありません"));
    }
    layout.addWidget(&sample);
    QLabel preview;
    preview.setObjectName("themePreview");
    preview.setAlignment(Qt::AlignCenter);
    preview.setMinimumHeight(62);
    layout.addWidget(&preview);
    QLabel hint(Ui("预览会自动调整对比度，保留所选原色。",
                   "Contrast is adjusted for display. The original color is saved.",
                   "元の色を保存し、表示時にコントラストを調整します。"));
    desktop::SetupMessage(hint, desktop::TextRole::Caption);
    layout.addWidget(&hint);
    QHBoxLayout files;
    QPushButton load(Ui("导入…", "Import…", "インポート…"));
    QPushButton save(Ui("导出…", "Export…", "エクスポート…"));
    files.addWidget(&load);
    files.addWidget(&save);
    layout.addLayout(&files);
    QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto* accept = buttons.button(QDialogButtonBox::Ok);
    accept->setText(Ui("使用配色", "Use colors", "この配色を使用"));
    buttons.button(QDialogButtonBox::Cancel)->setText(Ui("取消", "Cancel", "キャンセル"));
    layout.addWidget(&buttons);
    auto draft = [&]
    {
        return CustomTheme(background.currentIndex() == 1, QColor(rgb.text()));
    };
    auto render = [&]
    {
        const bool valid = rgb.hasAcceptableInput();
        accept->setEnabled(valid);
        save.setEnabled(valid);
        if (!valid)
        {
            preview.setStyleSheet(QString());
            preview.setText(Ui("请输入 #RRGGBB", "Enter #RRGGBB", "#RRGGBB を入力してください"));
            return;
        }
        const auto palette = draft().Palette();
        const auto accent = palette.color(QPalette::Accent).name();
        preview.setText(QString(Ui("显示效果  %1", "Preview  %1", "プレビュー  %1")).arg(accent));
        preview.setStyleSheet(
            QString("color: %1; background: %2; border: 2px solid %1; border-radius: 8px; font-weight: bold;")
                .arg(accent, palette.alternateBase().color().name()));
    };
    auto display = [&](const CustomTheme& value)
    {
        background.setCurrentIndex(value.dark ? 1 : 0);
        rgb.setText(value.accent.name());
    };
    QObject::connect(&rgb, &QLineEdit::textChanged, &editor, render);
    QObject::connect(&background, &QComboBox::currentIndexChanged, &editor, render);
    QObject::connect(&sample, &QPushButton::clicked, &editor,
                     [&]
                     {
                         rgb.setText(sampled.name());
                     });
    QObject::connect(&pick, &QPushButton::clicked, &editor,
                     [&]
                     {
                         const auto color = QColorDialog::getColor(
                             rgb.hasAcceptableInput() ? draft().accent : theme.accent, &editor, pick.text());
                         if (color.isValid())
                         {
                             rgb.setText(color.name());
                         }
                     });
    const QString filter = "ATRIBOX (*.json)";
    QObject::connect(&load, &QPushButton::clicked, &editor,
                     [&]
                     {
                         const auto path =
                             QFileDialog::getOpenFileName(&editor, load.text(), QString(), filter);
                         if (path.isEmpty())
                         {
                             return;
                         }
                         QFile input(path);
                         if (input.open(QIODevice::ReadOnly))
                         {
                             const auto bytes = input.read(4097);
                             if (input.error() == QFile::NoError && bytes.size() <= 4096)
                             {
                                 if (auto imported = CustomTheme::Decode(bytes))
                                 {
                                     display(*imported);
                                     return;
                                 }
                             }
                         }
                         QMessageBox::warning(&editor, brandName,
                                              Ui("无法读取主题，请检查文件格式和版本。",
                                                 "Cannot read theme. Check the format and version.",
                                                 "テーマの形式とバージョンを確認してください。"));
                     });
    QObject::connect(
        &save, &QPushButton::clicked, &editor,
        [&]
        {
            const auto path =
                QFileDialog::getSaveFileName(&editor, save.text(), "ATRIBOX-theme.json", filter);
            if (path.isEmpty())
            {
                return;
            }
            QSaveFile output(path);
            const auto bytes = draft().Encode();
            if (!output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size() || !output.commit())
            {
                QMessageBox::warning(&editor, brandName,
                                     Ui("主题导出失败", "Could not export theme", "テーマを書き出せません"));
            }
        });
    QObject::connect(&buttons, &QDialogButtonBox::accepted, &editor, &QDialog::accept);
    QObject::connect(&buttons, &QDialogButtonBox::rejected, &editor, &QDialog::reject);
    display(theme);
    if (editor.exec() != QDialog::Accepted || !rgb.hasAcceptableInput())
    {
        return false;
    }
    theme = draft();
    return true;
}
