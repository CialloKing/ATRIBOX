#include "components/appearance.hpp"
#include "components/confirmation.hpp"
#include "components/feedback.hpp"
#include "components/layouts.hpp"
#include "components/settings_group.hpp"
#include "components/widgets.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QCommandLineParser>
#include <QFontDatabase>
#include <QGridLayout>
#include <QHeaderView>
#include <QLineEdit>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QTableWidget>

namespace
{
using namespace desktop;

class Gallery final : public QWidget
{
  public:
    explicit Gallery(bool dark)
    {
        setWindowTitle("ATRIBOX 组件库");
        setObjectName("window");
        resize(960, 736);
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(24, 18, 24, 20);
        layout->setSpacing(16);
        auto* bar = new ToolRow;
        bar->first->addWidget(Label(windowTitle(), TextRole::Heading));
        bar->first->addStretch();
        auto* modes = new Segments;
        auto* light = modes->Add("浅色", "light");
        auto* night = modes->Add("深色", "dark");
        bar->second->addWidget(modes);
        bar->second->addWidget(&accent_);
        auto* reset = Button("重置配色", {}, ButtonRole::Tertiary);
        bar->second->addWidget(reset);
        layout->addWidget(bar);

        auto* scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        auto* body = new QWidget;
        auto* samples = new QVBoxLayout(body);
        samples->setContentsMargins(0, 0, 0, 0);
        samples->setSpacing(16);
        scroll->setWidget(body);
        layout->addWidget(scroll);

        Buttons(samples);
        auto* middle = new QHBoxLayout;
        middle->setSpacing(16);
        samples->addLayout(middle);
        Typography(middle);
        Options(middle);
        Icons(samples);
        auto* metrics = new QHBoxLayout;
        metrics->setSpacing(16);
        AddMetric(metrics, "作品总数", "128");
        AddMetric(metrics, "累计时长", "326 h");
        AddMetric(metrics, "本周游玩", "4 h 20 min");
        samples->addLayout(metrics);
        Preview(samples);
        samples->addStretch();

        (dark ? night : light)->setChecked(true);
        connect(night, &QPushButton::toggled, this, &Gallery::Reset);
        connect(reset, &QPushButton::clicked, this,
                [this]
                {
                    Reset(theme_.dark);
                });
        connect(&animations_, &QCheckBox::toggled, this, &Gallery::Apply);
        connect(&accent_, &QPushButton::clicked, this,
                [this]
                {
                    const auto color = QColorDialog::getColor(theme_.accent, this, "选择强调色");
                    if (color.isValid())
                    {
                        theme_.accent = color;
                        Apply();
                    }
                });
        Reset(dark);
    }

  private:
    void Reset(bool dark)
    {
        theme_ = dark ? CustomTheme::Dark() : CustomTheme();
        Apply();
    }

    void Apply()
    {
        ApplyWidgetTheme(theme_, animations_.isChecked());
        accent_.setText("强调色  " + theme_.accent.name().toUpper());
        accent_.setToolTip("对比度校正后  " + palette().accent().color().name().toUpper());
    }

    QPushButton* Sample(QGridLayout* grid, const QString& name, const QString& text = {},
                        ButtonRole role = ButtonRole::Normal)
    {
        auto* button = Button(text, name, role);
        if (text.isEmpty())
        {
            button->setAccessibleName(name);
        }
        // 链接和普通按钮高度不同，统一按两行对齐控件和 API 名称。
        const auto column = grid->count() / 2;
        grid->setColumnStretch(column, 1);
        grid->addWidget(button, 0, column, Qt::AlignCenter);
        grid->addWidget(Label(name), 1, column, Qt::AlignCenter);
        connect(button, &QPushButton::clicked, this,
                [this, name, text]
                {
                    Notify(*this, text.isEmpty() ? QString("Symbol(Glyph::%1)").arg(name)
                                                 : "ButtonRole::" + name + "  ·  " + text);
                });
        return button;
    }

    void Buttons(QBoxLayout* parent)
    {
        auto* card = AddCard(parent, "操作按钮", Label("ButtonRole"));
        auto* grid = new QGridLayout;
        card->addLayout(grid);
        Sample(grid, "Primary", "启动游戏", ButtonRole::Primary)->setIcon(Symbol(Glyph::Play, true));
        Sample(grid, "Normal", "编辑资料", ButtonRole::Normal);
        Sample(grid, "Tertiary", "刷新", ButtonRole::Tertiary);
        Sample(grid, "Destructive", "移除作品", ButtonRole::Destructive);
        Sample(grid, "Link", "查看详情", ButtonRole::Link);
        Sample(grid, "SideAction", "游玩记录", ButtonRole::SideAction);
        Sample(grid, "Disabled", "不可用", ButtonRole::Primary)->setEnabled(false);
    }

    void Typography(QBoxLayout* parent)
    {
        auto* card = AddCard(parent, "文字层级", Label("TextRole"));
        const auto sample = [card](const char* text, TextRole role, const char* name)
        {
            auto* line = new QHBoxLayout;
            line->addWidget(Label(text, role), 1);
            line->addWidget(Label(name));
            card->addLayout(line);
        };
        sample("游戏库", TextRole::Heading, "Heading");
        sample("作品详情", TextRole::Title, "Title");
        sample("最近游玩", TextRole::CardTitle, "CardTitle");
        sample("上次游玩 · 昨天", TextRole::Body, "Body");
        sample("还没有游玩记录", TextRole::Empty, "Empty");
        sample("按 Ctrl+K 打开命令面板", TextRole::Caption, "Caption");
        sample("ATRIBOX  /  Qt Widgets", TextRole::Small, "Small");
    }

    void Options(QBoxLayout* parent)
    {
        auto* column = new QVBoxLayout;
        column->setSpacing(10);
        parent->addLayout(column, 1);
        auto* search = new QLineEdit;
        SetupSearch(*search, "搜索下方设置");
        column->addWidget(search);
        auto* group = new SettingsGroup(column, "设置分组");
        animations_.setChecked(true);
        group->Add("界面动效", &animations_, "悬停、点击和开关过渡");
        auto* density = new QComboBox;
        density->addItems({"极简", "标准", "详细"});
        density->setCurrentIndex(1);
        group->Add("封面墙信息", density);
        auto* width = new QSpinBox;
        width->setRange(176, 256);
        width->setValue(184);
        width->setSuffix(" px");
        group->Add("侧栏宽度", width);
        auto* empty = Label("没有匹配的设置", TextRole::Empty);
        empty->hide();
        column->addWidget(empty, 0, Qt::AlignCenter);
        column->addStretch();
        connect(search, &QLineEdit::textChanged, group,
                [group, empty](const QString& term)
                {
                    empty->setVisible(!group->Filter(term.trimmed()));
                });
    }

    void Preview(QBoxLayout* parent)
    {
        auto* confirm = Button("确认示例…", {}, ButtonRole::Tertiary);
        auto* card = AddCard(parent, "快照预览", confirm);
        auto* table = new QTableWidget(3, 3);
        SetupRowPreview(*table);
        table->setHorizontalHeaderLabels({"快照时间", "版本", "大小"});
        table->verticalHeader()->hide();
        table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        const QStringList rows[] = {{"今天  19:25", "标准版", "32 MB"},
                                    {"昨天  20:07", "标准版", "28 MB"},
                                    {"周一  18:46", "体验版", "12 MB"}};
        for (int i = 0; i < table->rowCount(); ++i)
        {
            for (int j = 0; j < table->columnCount(); ++j)
            {
                table->setItem(i, j, new QTableWidgetItem(rows[i][j]));
            }
        }
        table->selectRow(0);
        table->setMinimumHeight(152);
        card->addWidget(table);
        card->addWidget(Caption("选择一行，点击「确认示例」查看对话框。示例不会修改任何文件。"));
        connect(confirm, &QPushButton::clicked, this,
                [this, table]
                {
                    const int row = table->currentRow();
                    if (row < 0)
                    {
                        return;
                    }
                    const auto text = QString("移除 %1 的示例快照？").arg(table->item(row, 0)->text());
                    Confirmation prompt(QMessageBox::Question, "移除快照", text, this);
                    // 预览工具独立于桌面档案和翻译器。
                    auto* remove = prompt.button(QMessageBox::Yes);
                    remove->setText("移除");
                    SetRole(*remove, ButtonRole::Destructive);
                    prompt.button(QMessageBox::Cancel)->setText("取消");
                    if (prompt.exec() == QMessageBox::Yes)
                    {
                        Notify(*this, "已确认示例，快照保持不变");
                    }
                });
    }

    void Icons(QBoxLayout* parent)
    {
        auto* card = AddCard(parent, "图标", Label("Glyph"));
        auto* grid = new QGridLayout;
        card->addLayout(grid);
        const auto sample = [&](Glyph glyph, const char* name)
        {
            Sample(grid, name)->setIcon(Symbol(glyph));
        };
        sample(Glyph::Back, "Back");
        sample(Glyph::Up, "Up");
        sample(Glyph::Down, "Down");
        sample(Glyph::Chevron, "Chevron");
        sample(Glyph::Search, "Search");
        sample(Glyph::Info, "Info");
        sample(Glyph::More, "More");
        sample(Glyph::Plus, "Plus");
        sample(Glyph::Play, "Play");
        sample(Glyph::Star, "Star");
        sample(Glyph::Saved, "Saved");
    }

    CustomTheme theme_;
    QPushButton accent_;
    QCheckBox animations_;
};
} // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOption(QCommandLineOption("dark", "使用深色主题"));
    parser.addOption(QCommandLineOption("snapshot", "导出预览后退出", "png"));
    parser.process(app);
#ifdef Q_OS_WIN
    if (app.platformName() == "offscreen")
    {
        // Windows 的离屏插件不能自动找到系统中文字体。
        const auto fonts = qEnvironmentVariable("WINDIR") + "/Fonts/";
        QFontDatabase::addApplicationFont(fonts + "msyh.ttc");
        QFontDatabase::addApplicationFont(fonts + "msyhbd.ttc");
    }
#endif
    Gallery gallery(parser.isSet("dark"));
    gallery.show();
    if (parser.isSet("snapshot"))
    {
        app.processEvents();
        // 预览内容会随组件增加而变长，导出时包含滚动区域下方的示例。
        const auto* scroll = gallery.findChild<QScrollArea*>();
        gallery.resize(gallery.width(), gallery.height() + scroll->verticalScrollBar()->maximum());
        app.processEvents();
        return gallery.grab().save(parser.value("snapshot"), "PNG") ? 0 : 1;
    }
    return app.exec();
}
