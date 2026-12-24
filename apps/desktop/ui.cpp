#include "ui.hpp"
#include "core/result.hpp"

#include <QApplication>
#include <QTranslator>
#include <string_view>

namespace
{
// 便携包没有 Qt 翻译目录。按按钮的标准角色翻译，保留默认按钮、快捷键和确认结果。
class DialogTranslator final : public QTranslator
{
  public:
    using QTranslator::QTranslator;

    bool isEmpty() const override
    {
        return false;
    }

    QString translate(const char* context, const char* text, const char*, int) const override
    {
        const std::string_view group(context);
        const std::string_view key(text);
        if (group == "QPlatformTheme")
        {
            if (key == "&Yes" || key == "Yes")
            {
                return Ui("是(&Y)", "&Yes", "はい(&Y)");
            }
            if (key == "&No" || key == "No")
            {
                return Ui("否(&N)", "&No", "いいえ(&N)");
            }
            if (key == "OK")
            {
                return Ui("确定", "OK", "OK");
            }
            if (key == "Cancel")
            {
                return Ui("取消", "Cancel", "キャンセル");
            }
            if (key == "Close")
            {
                return Ui("关闭", "Close", "閉じる");
            }
            if (key == "Save")
            {
                return Ui("保存", "Save", "保存");
            }
        }
        if (group == "QMessageBox" && key == "Show Details...")
        {
            return Ui("显示详情…", "Show details…", "詳細を表示…");
        }
        if (group == "QMessageBox" && key == "Hide Details...")
        {
            return Ui("隐藏详情…", "Hide details…", "詳細を隠す…");
        }
        return QString();
    }
};
} // namespace

void SetUiLanguage(int language)
{
    uiLanguage = language == 1 || language == 2 ? language : 0;
    // 每次保存设置都会重建窗口。只安装一次，后续对话框在创建时读取当前语言。
    static const bool installed = qApp->installTranslator(new DialogTranslator(qApp));
    Q_UNUSED(installed);
}

QString ErrorText(const atri::Error& error)
{
    if (uiLanguage == 0)
    {
        return QString::fromStdString(error.message);
    }
    // 只在界面边界按稳定错误码选取提示。保留未映射的诊断，避免丢失排错信息。
    struct Message
    {
        std::string_view code;
        const char* english;
        const char* japanese;
    };
    // clang-format off
    static constexpr Message messages[] =
    {
        {"INVALID_QUERY", "Check the search term and its length.", "検索語と文字数を確認してください。"},
        {"INVALID_EXTERNAL_ID", "Check the provider and entry ID.", "取得元と作品 ID を確認してください。"},
        {"SUBJECT_NOT_FOUND", "This entry was not found.", "該当する作品が見つかりません。"},
        {"SOURCE_FIELD_MISSING", "No value for this field. Saved data kept.", "選択した項目が見つかりません。保存済みの情報を保持しました。"},
        {"SOURCE_TIMEOUT", "The provider timed out. Try again later.", "応答がありません。後で再試行してください。"},
        {"SOURCE_UNAVAILABLE", "Cannot reach the provider.", "情報源に接続できません。"},
        {"SOURCE_UNAUTHORIZED", "The provider rejected the access token.", "トークンが拒否されました。"},
        {"OAUTH_CONFIG", "Check the public client ID and callback port.", "公開クライアント ID とコールバックポートを確認してください。"},
        {"OAUTH_REJECTED", "Check the app settings and sign in again.", "アプリ設定を確認して再度ログインしてください。"},
        {"OAUTH_SCOPE", "Read access is missing. Check the scopes and sign in again.", "読み取り権限を確認して再度ログインしてください。"},
        {"OAUTH_CALLBACK", "Invalid sign-in callback. Try again.", "コールバックが無効です。再度ログインしてください。"},
        {"OAUTH_BUSY", "The account is updating. Try again later.", "アカウントを更新中です。しばらくしてからお試しください。"},
        {"OAUTH_REQUIRED", "Sign in first.", "先にログインしてください。"},
        {"SOURCE_WRITE_DENIED", "Check the token's write:collection permission.", "トークンの write:collection 権限を確認してください。"},
        {"ACCOUNT_MISMATCH", "This token belongs to a different account.", "別のアカウントのトークンです。"},
        {"ACCOUNT_REQUIRED", "Link your Bangumi account first.", "先に Bangumi と連携してください。"},
        {"INVALID_ACCOUNT", "Local permissions are damaged. Unlink and link again.", "権限設定が破損しています。連携を解除してから再連携してください。"},
        {"ACCOUNT_CHANGED", "Account or permissions changed. Preview again.", "アカウントか権限が変更されました。再確認してください。"},
        {"CANCELLED", "Cancelled.", "キャンセルしました。"},
        {"FILE_TRACE_DENIED", "Administrator access for file tracing was not granted. You can watch folders instead.", "ファイル追跡が許可されませんでした。フォルダー監視を利用できます。"},
        {"FILE_TRACE_UNAVAILABLE", "Cannot start file tracing. Check atribox-monitor.exe or try again later.", "ファイル追跡を開始できません。atribox-monitor.exe を確認するか、後でもう一度お試しください。"},
        {"MONITOR_FOLDER_FAILED", "Cannot watch a folder. Check access or deselect unavailable folders.", "フォルダーを監視できません。アクセス権または選択を確認してください。"},
        {"MONITOR_TIMEOUT", "No game detected. Check the installation and tracked programs.", "ゲームが見つかりません。インストール先と追跡プログラムを確認してください。"},
        {"OBSERVATION_CHANGED", "The installation or game changed. Reopen save rules.", "作品またはインストール先が変更されました。保存ルールを開き直してください。"},
        {"WRITE_UNVERIFIED", "The saved values differ. Preview again before retrying.", "保存された値が異なります。再試行の前に再確認してください。"},
        {"INVALID_CREDENTIAL", "Check the format of your credentials.", "認証情報の形式を確認してください。"},
        {"CREDENTIAL_TOO_LONG", "Token exceeds the Windows credential size limit.", "Windows 資格情報のサイズ上限を超えています。"},
        {"CREDENTIAL_WRITE_FAILED", "Could not save the Windows credential.", "Windows 資格情報を保存できません。"},
        {"CREDENTIAL_DELETE_FAILED", "Could not remove the Windows credential.", "Windows 資格情報を削除できません。"},
        {"SOURCE_TOKEN_REQUIRED", "Set a token in Settings → External accounts.", "設定の「外部アカウント」でトークンを設定してください。"},
        {"SOURCE_ORDER_WRITE_FAILED", "Could not save source priorities. Check the profile folder.", "優先順位を保存できません。プロファイルのフォルダーを確認してください。"},
        {"NETWORK_UNAVAILABLE", "Check your network and proxy settings.", "ネットワークとプロキシ設定を確認してください。"},
        {"INVALID_RESPONSE", "Could not read the response.", "応答を読み取れません。"},
        {"RESPONSE_TOO_LARGE", "The response exceeds the download limit.", "ダウンロードの上限を超えています。"},
        {"BINDING_CONFLICT", "Check existing links for this game and entry ID.", "作品と外部 ID の既存の連携を確認してください。"},
        {"BINDING_REQUIRED", "Link this edition to the target first.", "先にこの版を同期先に関連付けてください。"},
        {"EXECUTABLE_EXCLUDED", "Check the selected batch and exclusions. The registered program must be included.", "選択したバッチと除外設定を確認してください。登録したプログラムが必要です。"},
        {"PLAN_CHANGED", "The reviewed data has changed. Preview again.", "確認した内容が変わりました。もう一度確認してください。"},
        {"NO_SPACE", "Not enough free space to stage the files.", "ファイルの一時保存に必要な空き容量が不足しています。"},
        {"UNSAFE_PATH", "Check the folder, links, and overlap with other installations or protected data.", "フォルダー、リンク、別のインストール先や保護データとの重複を確認してください。"},
        {"INVALID_FIELD", "Check the field and value length.", "項目と文字数を確認してください。"},
        {"INVALID_FILTER", "Check the filter values and date ranges.", "絞り込み条件と日付の範囲を確認してください。"},
        {"INVALID_TEXT", "Enter a nonempty value without null characters.", "空欄とヌル文字は使用できません。"},
        {"INVALID_SHORTCUT", "Select a shortcut to a local program.", "ローカルのプログラムへのショートカットを選択してください。"},
        {"INVALID_SCAN_ROOT", "Check the scan location and depth.", "検索場所と階層の深さを確認してください。"},
        {"STEAM_LIBRARY_NOT_FOUND", "Choose steamapps or its parent folder.", "steamapps またはその親フォルダーを選択してください。"},
        {"SCAN_FAILED", "Cannot scan this location. Check the drive and permissions.", "検索できません。ドライブとアクセス権を確認してください。"},
        {"GAME_NOT_FOUND", "Game unavailable. Refresh the library.", "作品が見つかりません。ライブラリを更新してください。"},
        {"REVISION_CONFLICT", "The record changed. Reload and review it again.", "内容が変更されました。再読み込みして確認してください。"},
        {"COLLECTION_EXISTS", "A collection already has this name.", "同名の分類が既にあります。"},
        {"COLLECTION_NOT_FOUND", "Collection not found. Refresh the library.", "分類が見つかりません。ライブラリを更新してください。"},
        {"INSTALLATION_EXISTS", "This program is already registered.", "このプログラムは登録済みです。"},
        {"INSTALLATION_NOT_FOUND", "Select an available installation.", "利用できるインストール先を選択してください。"},
        {"DEVICE_NOT_FOUND", "Device no longer available. Refresh the list.", "端末が見つかりません。リストを更新してください。"},
        {"DEVICE_NAME_CONFLICT", "That device name is taken.", "端末名は既に使用されています。"},
        {"INVALID_DEVICE_NAME", "Use a single line of up to 256 bytes.", "端末名は 1 行、256 バイト以内で入力してください。"},
        {"DEVICE_CHANGED", "The active device changed. Review it again.", "使用中の端末が変わりました。再確認してください。"},
        {"OTHER_DEVICE_INSTALLATION", "Unlink this game on other devices first.", "先に他の端末のインストールを解除してください。"},
        {"WORKER_BUSY", "Stop this profile's background service first.", "このプロファイルのバックグラウンド処理を停止してください。"},
        {"TASK_BUSY", "Wait for active tasks to finish or pause them.", "実行中のタスクが完了するまで待つか一時停止してください。"},
        {"EXECUTABLE_NOT_FOUND", "Program not found. Check its path and drive.", "プログラムが見つかりません。パスとドライブを確認してください。"},
        {"EXECUTABLE_CHANGED", "The program path changed. Check the installation.", "パスが変更されました。インストール先を確認してください。"},
        {"GAME_RUNNING", "Wait for the game and session to finish.", "ゲームとセッションが終了するまでお待ちください。"},
        {"GAME_STARTING", "The game is starting. Please wait.", "ゲームの起動中です。しばらくお待ちください。"},
        {"GAME_WINDOW_UNAVAILABLE", "Cannot switch to the running game window.", "実行中のゲーム画面に切り替えられません。"},
        {"STEAM_APP_UNAVAILABLE", "Install or verify the game in Steam. If it moved, locate its program again.", "Steam でゲームをインストールするか、ファイルの整合性を確認してください。移動後はプログラムを再指定してください。"},
        {"STEAM_APP_MISMATCH", "Scan again and check the Steam AppID and installation folder.", "再スキャンして Steam AppID とインストール先を確認してください。"},
        {"STEAM_LAUNCH_FAILED", "Install or repair the Steam client, then sign in and try again.", "Steam クライアントをインストールまたは修復し、ログインして再試行してください。"},
        {"PRESET_CHANGED", "The launch preset changed. Review it again.", "起動設定が変更されました。もう一度確認してください。"},
        {"PRESET_UNTRUSTED", "Review this launch preset on this device first.", "この端末で起動設定を確認してください。"},
        {"TRACKING_CONFLICT", "Another installation already tracks this program.", "別のインストール先でこのプログラムを計測中です。"},
        {"SESSION_NOT_FOUND", "Session not found.", "セッションが見つかりません。"},
        {"INVALID_DURATION", "Enter a nonnegative duration in seconds.", "秒数には 0 以上の値を入力してください。"},
        {"INVALID_ROUTE", "Check the status, date (YYYY-MM-DD) and rating (0–10).", "状態、日付（YYYY-MM-DD）、評価（0～10）を確認してください。"},
        {"ROUTE_EXISTS", "A route already has this name.", "同名のルートが既にあります。"},
        {"SCREENSHOT_CHANGED", "Screenshot changed. The local file has been kept.", "画像が変更されています。ローカルファイルを保持しました。"},
        {"INVALID_SCREENSHOT", "Check that the file is a complete PNG within the size limits.", "PNG が正常でサイズ制限内か確認してください。"},
        {"SPOILER_BACKGROUND", "A spoiler screenshot cannot be used as a background.", "ネタバレ画像は背景に設定できません。"},
        {"UNLOCK_FAILED", "Could not verify the passphrase.", "パスフレーズを確認できません。"},
        {"UNLOCK_REQUIRED", "Enter the local passphrase.", "この端末のパスフレーズを入力してください。"},
        {"WEAK_PASSWORD", "Use at least 8 UTF-8 bytes for the new passphrase.", "新しいパスフレーズは UTF-8 で 8 バイト以上にしてください。"},
        {"PRIVACY_STATE_CHANGED", "Privacy settings changed. Refresh the library.", "公開設定が変更されました。ライブラリを更新してください。"},
        {"DATABASE_BUSY", "The database is busy. Try again later.", "データベースを使用中です。後で再試行してください。"},
        {"DATABASE_NOT_FOUND", "No database found to back up.", "対象のデータベースが見つかりません。"},
        {"BACKUP_IO_FAILED", "Check backup permissions and free space.", "バックアップ先の権限と空き容量を確認してください。"},
        {"DAMAGED_BACKUP", "Backup verification failed. Choose another copy.", "検証に失敗しました。別のバックアップを選択してください。"},
        {"BACKUP_NOT_FOUND", "Backup not found.", "バックアップが見つかりません。"},
        {"SAVE_BUSY", "These saves are in use. Try again later.", "セーブデータを使用中です。後で再試行してください。"},
        {"SAVE_CHANGED", "Saves changed during the operation. Try again.", "処理中にセーブデータが変わりました。再試行してください。"},
        {"SAVE_OFFLINE", "The drive containing the saves is offline.", "セーブデータのドライブがオフラインです。"},
        {"RULE_NOT_FOUND", "Preview and confirm the save rules first.", "保存ルールをプレビューして確定してください。"},
        {"SNAPSHOT_NOT_FOUND", "Snapshot unavailable for this game or edition.", "この作品またはバージョンのスナップショットが見つかりません。"},
        {"REMOTE_NOT_FOUND", "Sync target not found.", "同期先が見つかりません。"},
        {"REMOTE_CHANGED", "The sync target changed. Preview again.", "同期先が変更されました。再度プレビューしてください。"},
        {"ROUTE_DENIED", "Check the allowed data and direction for this sync target.", "同期先で許可されたデータと転送方向を確認してください。"}
    };
    // clang-format on
    for (const auto& message : messages)
    {
        if (message.code == error.code)
        {
            return uiLanguage == 1 ? message.english : message.japanese;
        }
    }
    const auto detail = QString::fromStdString(error.message);
    if (error.code == "SOURCE_HTTP_ERROR")
    {
        const auto http = detail.indexOf("HTTP ");
        if (http >= 0)
        {
            return QString(Ui("数据源返回 %1", "Provider returned %1", "取得元の応答は %1 です。"))
                .arg(detail.mid(http));
        }
    }
    return detail;
}
