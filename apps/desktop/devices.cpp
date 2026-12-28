#include "application/devices.hpp"
#include "components/widgets.hpp"
#include "library_window.hpp"
#include "ui.hpp"

#include <QDialog>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

bool ChooseDevice(QWidget* parent, const std::filesystem::path& file)
{
    using namespace atri;
    QDialog dialog(parent);
    dialog.setWindowTitle(Ui("便携档案与设备", "Profile devices", "プロファイルと端末"));
    dialog.resize(700, 415);
    QVBoxLayout layout(&dialog);
    QLabel help(Ui("选择这台电脑的设备身份。各设备分别保存安装路径和当前进度。创建身份后仍需选择，程序不会自"
                   "动识别电脑。",
                   "Choose the identity for this computer. Installations and current saves are separate. New "
                   "devices are not selected automatically.",
                   "この端末の識別情報を選んでください。インストール先と現在の進行状況は端末別に保存します。"
                   "自動切り替えは行いません。"));
    desktop::SetupMessage(help, desktop::TextRole::Caption);
    layout.addWidget(&help);
    QTreeWidget devices;
    devices.setObjectName("profileDevices");
    devices.setRootIsDecorated(false);
    devices.setHeaderLabels(QStringList() << Ui("设备名称", "Device", "端末名")
                                          << Ui("安装数", "Installs", "インストール数") << "ID");
    devices.header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    devices.setColumnWidth(0, 200);
    layout.addWidget(&devices, 1);
    QLabel status;
    desktop::SetupMessage(status);
    layout.addWidget(&status);
    QDialogButtonBox buttons;
    auto* create =
        buttons.addButton(Ui("新建设备", "New device", "端末を追加"), QDialogButtonBox::ActionRole);
    auto* rename = buttons.addButton(Ui("改名", "Rename", "名前の変更"), QDialogButtonBox::ActionRole);
    auto* select = buttons.addButton(Ui("使用所选设备", "Use selected device", "この端末を使用"),
                                     QDialogButtonBox::AcceptRole);
    create->setObjectName("createDevice");
    rename->setObjectName("renameDevice");
    select->setObjectName("selectDevice");
    buttons.addButton(QDialogButtonBox::Cancel);
    layout.addWidget(&buttons);
    std::string current;
    auto update = [&](const DeviceRequest& request)
    {
        const auto response = Devices(file, request);
        if (const auto* error = std::get_if<Error>(&response))
        {
            status.setText(error->code == "GAME_NOT_FOUND"
                               ? Ui("请先登记作品，再管理设备。", "Add a game before managing devices.",
                                    "先に作品を登録してください。")
                               : ErrorText(*error));
            return false;
        }
        const auto& result = std::get<nlohmann::json>(response);
        current = result.at("current_id").get<std::string>();
        const auto selected = result.value("id", current);
        status.clear();
        devices.clear();
        for (const auto& device : result.at("devices"))
        {
            const auto id = device.at("id").get<std::string>();
            const auto name = QString::fromStdString(device.at("name").get<std::string>());
            const auto text = name.isEmpty() ? QString(Ui("初始设备", "Initial device", "初期端末")) : name;
            auto* row = new QTreeWidgetItem(&devices);
            row->setText(0, id == current
                                ? QString(Ui("%1（当前）", "%1 (current)", "%1（使用中）")).arg(text)
                                : text);
            row->setData(0, Qt::UserRole, name);
            row->setText(1, QString::number(device.at("installations").get<std::int64_t>()));
            row->setText(2, QString::fromStdString(id));
            if (id == selected)
            {
                devices.setCurrentItem(row);
            }
        }
        return true;
    };
    DeviceRequest list;
    list.action = "list";
    if (!update(list))
    {
        create->setEnabled(false);
        rename->setEnabled(false);
        select->setEnabled(false);
    }
    auto edit = [&](bool add)
    {
        auto* row = devices.currentItem();
        if (!row)
        {
            return;
        }
        bool ok = false;
        auto name = QInputDialog::getText(&dialog, dialog.windowTitle(),
                                          Ui("设备名称", "Device name", "端末名"), QLineEdit::Normal,
                                          add ? QString() : row->data(0, Qt::UserRole).toString(), &ok);
        if (ok)
        {
            DeviceRequest request;
            request.action = add ? "create" : "rename";
            request.name = name.toStdString();
            request.id = add ? "" : row->text(2).toStdString();
            request.confirmed = true;
            update(request);
        }
    };
    QObject::connect(create, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         edit(true);
                     });
    QObject::connect(rename, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         edit(false);
                     });
    QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(
        select, &QPushButton::clicked, &dialog,
        [&]
        {
            auto* row = devices.currentItem();
            if (!row)
            {
                return;
            }
            DeviceRequest request;
            request.action = "select";
            request.from = current;
            request.id = row->text(2).toStdString();
            if (request.id != current)
            {
                QMessageBox box(
                    QMessageBox::Warning, dialog.windowTitle(),
                    QString(
                        Ui("切换至 %1？\n%2\n\n请先结束游戏和后台任务。切换会撤销助手、私密同步和 Bangumi "
                           "授权。目标设备需重新信任启动方案并核对路径及凭据。原设备的安装路径保留。",
                           "Switch to %1?\n%2\n\nStop games and background tasks first. This revokes agent, "
                           "private sync and Bangumi access. Review launch presets, paths and credentials on "
                           "the selected device. Existing installation paths are kept.",
                           "%1 "
                           "に切り替えますか？\n%"
                           "2\n\nゲームとバックグラウンド処理を終了してください。エージェント、非公開同期、Ba"
                           "ngumi "
                           "の権限は解除されます。起動設定、パスと認証情報を再確認してください。元の端末のパ"
                           "スは保持します。"))
                        .arg(row->text(0), row->text(2)),
                    QMessageBox::Yes | QMessageBox::Cancel, &dialog);
                box.setTextFormat(Qt::PlainText);
                box.setDefaultButton(QMessageBox::Cancel);
                if (box.exec() != QMessageBox::Yes)
                {
                    return;
                }
            }
            request.confirmed = true;
            if (update(request))
            {
                dialog.accept();
            }
        });
    return dialog.exec() == QDialog::Accepted;
}
