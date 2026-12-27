#include "ui.hpp"
#include "core/result.hpp"
#include "motion.hpp"

#include <QApplication>
#include <QIconEngine>
#include <QLabel>
#include <QPainter>
#include <QTimer>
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
    const auto describe = [&](const QString& text)
    {
        const auto code = QString::fromStdString(error.code);
        if (text.isEmpty())
        {
            return code;
        }
        if (error.code.starts_with("GIT_") || error.code.starts_with("GITHUB_"))
        {
            return text + "  [" + code + "]";
        }
        return text;
    };
    if (uiLanguage == 0)
    {
        return describe(QString::fromStdString(error.message));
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
        {"UNSUPPORTED_IMAGE_SOURCE", "This image URL is not supported.", "この画像の取得元には対応していません。"},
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
        {"SYSTEM_PROXY_FAILED", "Cannot read the Windows system proxy. Check the proxy address and automatic configuration script.", "Windows のシステムプロキシを取得できません。プロキシのアドレスと自動構成スクリプトを確認してください。"},
        {"REMOTE_PROXY_UNRESOLVED", "Cannot resolve the sync proxy. Check its address and DNS.", "同期プロキシの名前を解決できません。アドレスと DNS を確認してください。"},
        {"REMOTE_PROXY_AUTH_REQUIRED", "Proxy login required (HTTP 407). Check the proxy credentials. Keep the sync target password unchanged.", "プロキシ認証が必要です（HTTP 407）。同期先のパスワードは変更せず、プロキシの認証情報を確認してください。"},
        {"REMOTE_PROXY_TUNNEL_FAILED", "The proxy could not open a tunnel to the sync target. Check its port and allowed hosts.", "同期先へのプロキシトンネルを開けません。ポートと許可先を確認してください。"},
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
        {"MONITOR_STARTUP_FAILED", "Could not change monitoring. Check Windows startup apps and the Startup folder.", "監視を変更できません。Windows のスタートアップ設定とフォルダーを確認してください。"},
        {"WORKER_START_FAILED", "Could not start the background service. Check that atriboxd.exe is available.", "バックグラウンド処理を開始できません。atriboxd.exe を確認してください。"},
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
        {"IDENTITY_CONFIRMATION_REQUIRED", "Review the suggested match in Sync center.", "同期センターで作品の候補を確認してください。"},
        {"IDENTITY_CONFLICT", "The linked game, UUID or external IDs disagree. Review the match.", "連携先、UUID、外部 ID が一致しません。作品を確認してください。"},
        {"REMOTE_EDITION_NOT_FOUND", "Check the remote and select a compatible edition.", "同期先で互換性のある版を選択してください。"},
        {"PARTIAL_FAILURE", "Some games did not sync. Check each edition.", "一部の作品が同期できませんでした。版ごとの結果を確認してください。"},
        {"GITHUB_LOGIN_REQUIRED", "No GitHub credentials available. Run gh auth login --hostname github.com.", "GitHub の認証情報がありません。gh auth login --hostname github.com を実行してください。"},
        {"GITHUB_AUTH_FAILED", "GitHub rejected the CLI login. Check gh auth status --hostname github.com and sign in again.", "GitHub CLI の認証が拒否されました。gh auth status --hostname github.com を確認し、再ログインしてください。"},
        {"GIT_UNAVAILABLE", "Install Git and check PATH. GitHub CLI also requires Git for sync.", "Git をインストールし PATH を確認してください。GitHub CLI での同期にも Git が必要です。"},
        {"GIT_IO_FAILED", "Check temporary storage space and permissions.", "一時フォルダーの空き容量と権限を確認してください。"},
        {"GIT_OUTPUT_LIMIT", "Git output exceeded 64 MiB. Check remote object sizes.", "Git 出力が 64 MiB を超えました。オブジェクトサイズを確認してください。"},
        {"GIT_DISK_FULL", "Free space on the cache and temporary drives.", "キャッシュと一時フォルダーの空き容量を確保してください。"},
        {"GIT_CACHE_LOCKED", "Git cache is locked. Wait for other sync operations to finish.", "Git キャッシュがロックされています。他の同期の完了を待ってください。"},
        {"GIT_FILE_ACCESS_DENIED", "Check file access to the Git repository and cache.", "Git リポジトリとキャッシュのファイル権限を確認してください。"},
        {"GIT_INIT_FAILED", "Cannot initialize Git cache. Check permissions and Git version.", "Git キャッシュを初期化できません。権限と Git バージョンを確認してください。"},
        {"GIT_IMPORT_FAILED", "Cannot import game and session records. Check the Git object store.", "作品と履歴を取り込めません。Git オブジェクトの保存先を確認してください。"},
        {"GIT_BLOB_FAILED", "Cannot write a Git blob. Check cache permissions.", "Git blob を書き込めません。キャッシュの権限を確認してください。"},
        {"GIT_TREE_READ_FAILED", "Cannot list the Git tree. Verify the remote tree.", "Git ツリーを取得できません。同期先のツリーを確認してください。"},
        {"GIT_TREE_WRITE_FAILED", "Cannot create the Git tree. Check the referenced objects.", "Git ツリーを作成できません。参照先のオブジェクトを確認してください。"},
        {"GIT_COMMIT_FAILED", "Cannot create a commit. Check the tree and parent commit.", "コミットを作成できません。ツリーと親コミットを確認してください。"},
        {"GIT_STATS_FAILED", "Cannot calculate Git storage usage. Check referenced objects.", "Git 使用量を計算できません。参照先を確認してください。"},
        {"GIT_OBJECT_FAILED", "Cannot read a Git object. Check the cache and repository integrity.", "Git オブジェクトを読み取れません。キャッシュと同期先の整合性を確認してください。"},
        {"GIT_AUTH_FAILED", "Git credentials were rejected. Update the saved login for this host.", "Git 認証が拒否されました。このホストの資格情報を更新してください。"},
        {"GIT_CREDENTIAL_REQUIRED", "Configure a Git HTTPS credential helper for this host.", "このホスト用の Git HTTPS 認証ヘルパーを設定してください。"},
        {"GIT_REPOSITORY_NOT_FOUND", "Repository missing or private. Check owner, name and read access.", "リポジトリが見つかりません。所有者、名前、読み取り権限を確認してください。"},
        {"GIT_FORBIDDEN", "Access denied (HTTP 403). Check read access and organization policy.", "アクセス拒否（HTTP 403）。読み取り権限と組織のポリシーを確認してください。"},
        {"GIT_WRITE_DENIED", "Check repository write access and token permissions.", "リポジトリへの書き込み権限とトークンの権限を確認してください。"},
        {"GIT_SSO_REQUIRED", "Authorize this credential for your organization's SSO.", "組織の SSO で資格情報を承認してください。"},
        {"GIT_SSH_HOST_CHANGED", "SSH host key changed. Verify the new fingerprint with the administrator.", "SSH ホスト鍵が変更されました。新しい指紋を管理者に確認してください。"},
        {"GIT_SSH_HOST_UNVERIFIED", "Verify the SSH host fingerprint before connecting.", "接続前に SSH ホストの指紋を確認してください。"},
        {"GIT_SSH_ALGORITHM", "No shared SSH host key algorithm. Check both SSH configurations.", "SSH ホスト鍵の共通アルゴリズムがありません。両側の設定を確認してください。"},
        {"GIT_SSH_KEY_REJECTED", "SSH public key rejected. Check your agent and account keys.", "SSH 公開鍵が拒否されました。エージェントとアカウントの鍵を確認してください。"},
        {"GIT_PROXY_AUTH_REQUIRED", "Proxy login required (HTTP 407). Check Git proxy credentials.", "プロキシ認証が必要です（HTTP 407）。Git のプロキシ資格情報を確認してください。"},
        {"GIT_PROXY_UNRESOLVED", "Cannot resolve the Git proxy. Check its hostname and DNS.", "プロキシ名を解決できません。ホスト名と DNS を確認してください。"},
        {"GIT_PROXY_TUNNEL_FAILED", "Proxy tunnel failed. Check proxy port and allowed hosts.", "プロキシトンネルを開けません。ポートと許可先を確認してください。"},
        {"GIT_DNS_FAILED", "Cannot resolve the repository host. Check its name and DNS.", "同期先のホスト名を解決できません。名前と DNS を確認してください。"},
        {"GIT_TLS_CERTIFICATE", "Certificate verification failed. Check the clock and trusted roots.", "証明書の検証に失敗しました。時計と信頼済みルートを確認してください。"},
        {"GIT_TLS_FAILED", "TLS handshake failed. Check the HTTPS proxy and TLS settings.", "TLS 接続に失敗しました。HTTPS プロキシと TLS 設定を確認してください。"},
        {"GIT_RATE_LIMITED", "Request limit reached. Wait before retrying.", "リクエストの上限です。しばらく待ってください。"},
        {"GIT_CONNECTION_FAILED", "Cannot connect to the server. Check the port and firewall.", "サーバーに接続できません。ポートとファイアウォールを確認してください。"},
        {"GIT_NETWORK_UNREACHABLE", "Network unreachable. Check connectivity and VPN routes.", "ネットワークに到達できません。接続と VPN を確認してください。"},
        {"GIT_CONNECTION_REFUSED", "Connection refused. Check that the service is listening on this port.", "接続が拒否されました。ポートとサービスの稼働状況を確認してください。"},
        {"GIT_OBJECT_FORMAT_MISMATCH", "Git cache and remote object formats differ (SHA-1 / SHA-256). Preview again, then check Git and the target URL if this persists.", "Git キャッシュと同期先のオブジェクト形式（SHA-1 / SHA-256）が異なります。再度プレビューし、解消しなければ Git のバージョンと同期先を確認してください。"},
        {"GIT_CONNECTION_LOST", "Connection lost during transfer. Check the remote before retrying.", "転送中に切断されました。再試行前に同期先を確認してください。"},
        {"GIT_SERVER_ERROR", "Git server or gateway error. Check service status and retry later.", "サーバーまたはゲートウェイの障害です。復旧後に再試行してください。"},
        {"GIT_PROTECTED_BRANCH", "Branch protection blocked the push. Check main and saves rules.", "ブランチ保護で拒否されました。main と saves のルールを確認してください。"},
        {"GIT_PROTECTED_TAG", "Protected snapshot tag. Check saves/ tag rules.", "スナップショットタグが保護されています。saves/ のルールを確認してください。"},
        {"GIT_RULE_VIOLATION", "Push violates repository rules. Review the affected branch or tag ruleset.", "リポジトリの規則違反です。ブランチとタグのルールセットを確認してください。"},
        {"GIT_HOOK_REJECTED", "Server hook rejected the push. Check with the repository administrator.", "サーバーフックが拒否しました。管理者に確認してください。"},
        {"GIT_FILE_TOO_LARGE", "A file exceeds the host limit. Review large save files.", "単一ファイルの上限を超えました。大きなセーブファイルを確認してください。"},
        {"GIT_PUSH_TOO_LARGE", "Upload too large. Sync smaller batches or check proxy limits.", "送信量が上限を超えました。分割するかプロキシの上限を確認してください。"},
        {"GIT_TIMEOUT", "Reading remote references timed out. Check your network and proxy.", "同期先の参照取得がタイムアウトしました。接続とプロキシを確認してください。"},
        {"GIT_FETCH_TIMEOUT", "Git download timed out. Check bandwidth and retry.", "ダウンロードがタイムアウトしました。帯域を確認して再試行してください。"},
        {"GIT_PUSH_TIMEOUT", "Push timed out. Check remote updates before retrying.", "送信がタイムアウトしました。再試行前に同期先を確認してください。"},
        {"GIT_LOCAL_TIMEOUT", "Local Git timed out. Check disk activity.", "ローカル Git がタイムアウトしました。ディスクの負荷を確認してください。"},
        {"GIT_REMOTE_UNAVAILABLE", "Cannot list remote references. Verify the repository URL with Git.", "同期先の参照一覧を取得できません。Git で URL を確認してください。"},
        {"GIT_FETCH_FAILED", "Cannot fetch Git objects. Check remote branches, tags and objects.", "Git オブジェクトを取得できません。同期先のブランチ、タグ、オブジェクトを確認してください。"},
        {"GIT_PUSH_REJECTED", "Remote references did not update as planned. Check policy and preview again.", "同期先の参照が予定どおり更新されませんでした。設定を確認して再度プレビューしてください。"},
        {"REMOTE_CHANGED", "The sync target changed. Preview again.", "同期先が変更されました。再度プレビューしてください。"},
        {"ROUTE_DENIED", "Check the allowed data and direction for this sync target.", "同期先で許可されたデータと転送方向を確認してください。"}
    };
    // clang-format on
    for (const auto& message : messages)
    {
        if (message.code == error.code)
        {
            return describe(uiLanguage == 1 ? message.english : message.japanese);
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
    return describe(detail);
}

// 和侧栏共用逻辑坐标与主题色，不依赖系统字体的特殊符号或额外的图像插件。
namespace
{
// 跟随系统切换明暗主题时，已有按钮也用最新调色板重新绘制图标。
class SymbolEngine final : public QIconEngine
{
  public:
    SymbolEngine(Glyph glyph, QPalette::ColorRole role) : glyph_(glyph), role_(role)
    {
    }

    QIconEngine* clone() const override
    {
        return new SymbolEngine(*this);
    }

    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override
    {
        QPixmap result(size);
        result.fill(Qt::transparent);
        QPainter painter(&result);
        paint(&painter, result.rect(), mode, state);
        return result;
    }

    void paint(QPainter* target, const QRect& rect, QIcon::Mode mode, QIcon::State) override
    {
        QPainter& painter = *target;
        painter.save();
        painter.translate(rect.topLeft());
        painter.scale(rect.width() / 20.0, rect.height() / 20.0);
        painter.setRenderHint(QPainter::Antialiasing);
        const auto color = qApp->palette().color(mode == QIcon::Disabled ? QPalette::PlaceholderText : role_);
        const auto glyph = glyph_;
        painter.setPen(QPen(color, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        switch (glyph)
        {
        case Glyph::Chevron:
            painter.drawPolyline(QPolygon() << QPoint(5, 8) << QPoint(10, 13) << QPoint(15, 8));
            break;
        case Glyph::Search:
            painter.drawEllipse(QPointF(8, 8), 6, 6);
            painter.drawLine(13, 13, 18, 18);
            break;
        case Glyph::Info:
            painter.drawEllipse(QPointF(10, 10), 8, 8);
            painter.drawPoint(10, 6);
            painter.drawLine(10, 10, 10, 14);
            break;
        case Glyph::More:
            painter.setBrush(color);
            for (int x : {4, 10, 16})
            {
                painter.drawEllipse(QPointF(x, 10), 0.8, 0.8);
            }
            break;
        case Glyph::Play:
            painter.setBrush(color);
            painter.drawPolygon(QPolygon() << QPoint(5, 3) << QPoint(16, 10) << QPoint(5, 17));
            break;
        case Glyph::Star:
        case Glyph::Saved:
            if (glyph == Glyph::Saved)
            {
                painter.setBrush(color);
            }
            painter.drawPolygon(QPolygon() << QPoint(10, 2) << QPoint(13, 7) << QPoint(18, 8)
                                           << QPoint(14, 12) << QPoint(15, 18) << QPoint(10, 15)
                                           << QPoint(5, 18) << QPoint(6, 12) << QPoint(2, 8) << QPoint(7, 7));
            break;
        case Glyph::Plus:
            painter.drawLine(10, 3, 10, 17);
            painter.drawLine(3, 10, 17, 10);
            break;
        default:
            painter.translate(10, 10);
            painter.rotate(glyph == Glyph::Back ? -90 : glyph == Glyph::Down ? 180 : 0);
            painter.drawLine(0, -7, 0, 7);
            painter.drawPolyline(QPolygon() << QPoint(-6, -1) << QPoint(0, -7) << QPoint(6, -1));
        }
        painter.restore();
    }

  private:
    Glyph glyph_;
    QPalette::ColorRole role_;
};
} // namespace

QIcon Symbol(Glyph glyph, bool primary)
{
    return QIcon(new SymbolEngine(glyph, primary ? QPalette::HighlightedText : QPalette::ButtonText));
}

void Notify(QWidget& window, const QString& message)
{
    auto* bar = window.findChild<QLabel*>("notification", Qt::FindDirectChildrenOnly);
    if (!bar)
    {
        bar = new QLabel(&window);
        bar->setObjectName("notification");
        bar->setTextFormat(Qt::PlainText);
        bar->setAttribute(Qt::WA_TransparentForMouseEvents);
        auto* timer = new QTimer(bar);
        timer->setSingleShot(true);
        QObject::connect(timer, &QTimer::timeout, bar, &QWidget::hide);
    }
    bar->setText(message);
    bar->adjustSize();
    const QPoint position((window.width() - bar->width()) / 2, window.height() - bar->height() - 22);
    bar->show();
    bar->raise();
    motion::Animate(*bar, 200, 22, 0,
                    [bar, position](double offset)
                    {
                        bar->move(position + QPoint(0, qRound(offset)));
                    });
    bar->findChild<QTimer*>()->start(2400);
}
