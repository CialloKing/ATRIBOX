#pragma once

#include "application/collections.hpp"
#include "application/launch.hpp"
#include <set>

#include <QSettings>
#include <QStringList>
#include <QSystemTrayIcon>
#include <QWidget>

#include <map>
#ifdef Q_OS_WIN
#include <memory>
#endif

class QAction;
class QBoxLayout;
class QButtonGroup;
class QComboBox;
class QScrollArea;
class QSplitter;
class QTabWidget;
class QTimer;
class QLabel;
class QLineEdit;
class QMenu;
class QListWidget;
class QVBoxLayout;
class GameList;
class OrderedList;
class QPushButton;

void ManageBackups(QWidget* parent, const std::filesystem::path& file, const atri::Error* failure = nullptr);
bool ChooseDevice(QWidget* parent, const std::filesystem::path& file);

class LibraryWindow : public QWidget
{
  public:
    explicit LibraryWindow(const std::filesystem::path& directory);
    void ShowGamePage(const QString& id);
    void Scan(const QString& root, bool steamMode = false);

#ifdef Q_OS_WIN
    ~LibraryWindow() override;
#endif

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
#ifdef Q_OS_WIN
    bool nativeEvent(const QByteArray& type, void* message, qintptr* result) override;
#endif
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

  private:
    enum class Action
    {
        Edit,
        Install
    };

    void Rebuild();
    enum class Page
    {
        Library,
        Home,
        Statistics,
        Sync,
        Settings
    };
    void Navigate(Page page, bool remember = true);
    void Back();
    void UpdateHeader();
    void ForgetPage(Page page);
    QWidget* Preferences();
    QWidget* StatisticsPage();
    void OpenSync(bool selected = false);
    QScrollArea* extra_;
    QWidget* extraPanel_;
    QWidget* header_ = nullptr;
    QPushButton* back_;
    QPushButton* syncButton_;
    std::map<Page, QPushButton*> buttons_;
    std::map<Page, QWidget*> pages_;
    std::vector<Page> history_;
    Page page_ = Page::Library;
    int libraryScroll_ = 0;
    std::string libraryStamp_;
    bool syncDirty_ = false;
    bool SyncBusy() const;
    void UpdateTray();
    void ShowJournal();
    void EditReview();
    QAction* review_;
    QWidget* pageInfo_;
    QLabel* personal_;
    void ShowGallery(const std::string& filter = "");

    void HideGame();
    void Unlock();
    QWidget* Header();
    QWidget* Browser();
    void Navigation();
    QSplitter* navigation_;
    static constexpr int navigationMinimum = 156;
    static constexpr int navigationMaximum = 480;
    void FillMetadata(bool selection);
    QAction* fillSelected_;
    QWidget* CollectionPanel();
    void EditCollection(const std::string& id = "");
    void Membership();
    void SetMember(const std::string& id, bool member);
    void UpdateCollections();
    void UpdateCollectionOrder();
    void MoveItem(const std::string& id, const std::string& game, const std::string& before);
    const atri::Collection* SelectedCollection() const;
    atri::CollectionList collections_;
    std::string collection_;
    std::string developer_;
    QLabel* developerHeading_;
    QListWidget* developers_;
    void UpdateDevelopers();
    OrderedList* folders_;
    QAction* favorite_;
    QLabel* manualOrder_;
    void ShowHome();
    void ResumeGame(const std::string& id);
    void OpenGame(const std::string& id);
    std::string homeStamp_;
    QPushButton* homeButton_;
    QPushButton* libraryButton_;
    QScrollArea* home_ = nullptr;
    QWidget* browser_;
    QWidget* BatchPanel();
    void EditBatch();
    QWidget* batch_;
    QLabel* selection_;
    QComboBox* batchAction_;
    QComboBox* batchStatus_;
    QComboBox* batchCollection_;
    QLineEdit* batchTag_;
    QScrollArea* Details();
    void OpenGamePage(const std::string& homeGame = "");
    void LayoutDetails();
    void Refresh(const std::string& selectId = "", bool preserveSelection = false);
    struct LibraryRows;
    void LoadGames(const std::string& id, bool preserveSelection, bool background);
    void DisplayGames(LibraryRows rows, const std::string& id, bool preserveSelection);
    void SearchGames();
    QTimer* searchDelay_;
    unsigned searchVersion_ = 0;
    bool searching_ = false;
    void FillReceivedWorks();
    QLabel* metadataProgress_;
    QStringList metadataErrors_;
    std::vector<std::string> metadataTickets_;
    bool fillingMetadata_ = false;
    bool metadataChanged_ = false;
    void SetLayout(const QString& view);
    QSplitter* panes_;
    QWidget* inspector_;
    QString view_;
    void ShowDetails();
    void LoadDetailTab(int index);
    void CastSummary(QListWidget& list);
    void ResetDetailTabs();
    void OpenSaveFolder();
    void SaveTimeline(QWidget& page, const std::string& installation);
    QTabWidget* detailTabs_;
    QPushButton* launchOptions_;
    QMenu* launchMenu_;
    void PopulateLaunchMenu();
    void ShowMetadata(const QString& query, const QString& source, bool related);
    void ShowProgram();
    static constexpr int editionRole = Qt::UserRole + 1;
    void RememberProgram(const std::string& game, const std::string& selection);
    void ChooseCover();
    void EditMetadata();
    void ShowCast();
    void ShowSessions();
    enum class SaveAction
    {
        Browse,
        Backup,
        Restore,
        Rules,
        Sync
    };
    void ShowSaves(const std::string& initial = "", SaveAction action = SaveAction::Browse);
    void PreviewCover();
    void ShowCommands();
    QMenu* gameMenu_;
#ifdef Q_OS_WIN
    void RegisterCapture();
    void CaptureWindow();
    bool ReviewPreset(bool launch, atri::LaunchRequest* request = nullptr);
    bool hotkey_ = false;
    bool capturing_ = false;

    QComboBox* launchPresets_;
    QPushButton* reviewPreset_;
    void AfterLaunch(const std::string& game);
    struct SaveWatch;
    std::map<std::string, std::shared_ptr<SaveWatch>> saveWatches_;
    QPushButton* saveMonitor_;
    void MonitorLaunch(const std::string& gameId, const atri::LaunchRequest& request);
    void UpdateSaveMonitor(const std::string& installation);
    void ReviewSaveMonitor();
#endif
    QAction* launch_;
    QPushButton* primary_;
    void StartGame(bool automaticMonitor = true);
    void LaunchConfirmed(const std::string& gameId, const atri::LaunchRequest& request);
    void UpdateLaunch();
    std::set<std::string> launching_;
    atri::RunState state_ = atri::RunState::Idle;
    void OpenGameFolder();
    void ShowPlayStatus();
    void ChangePlayStatus(const QString& status);
    void RelocateProgram();
    void UnlinkProgram();
#ifdef _WIN32
    void UninstallProgram();
#endif
    void AddGames(const QStringList& paths);
    void ImportPaths(const QStringList& paths, const QString& source, bool steamMode = false);
    void AddGame(const QString& path = QString(), bool manual = false);
    void EditGame(Action action, const QString& initialPath = {});
    void RemoveGame();
    void ClearFilters();
    void EditFilters();
    bool Filtered() const;
    void LoadRule(const QVariantMap& rule);
    void UpdateRules();
    QComboBox* rules_;
    QPushButton* advanced_;
    QString ruleId_;
    QVariantMap conditions_;
    atri::LibraryFilter criteria_;
    void Report(const atri::Error& error);
    const atri::Game* Current() const;

    atri::Library library_;
    QString directory_;
    QSettings settings_;
    QSystemTrayIcon tray_;
    QWidget* content_ = nullptr;
    std::int64_t privacyGeneration_ = 0;
    QLineEdit* search_;
    QComboBox* filter_;
    QComboBox* sort_;
    QPushButton* direction_;
    QLabel* count_;
    GameList* items_;
    QWidget* empty_;
    QLabel* emptyMessage_;
    QPushButton* emptyAction_;
    QScrollArea* details_;
    QBoxLayout* detailBody_;
    QPushButton* pageButton_;
    QLabel* pageSummary_;
    QLabel* description_;
    std::string pageGame_;
    bool pageFromHome_ = false;
    class DetailCover;
    QWidget* art_ = nullptr;
    QLabel* title_;
    QLabel* subtitle_;
    QButtonGroup* playStatus_ = nullptr;
    QWidget* relatedPanel_;
    QVBoxLayout* relatedLayout_;
    QComboBox* programs_;
    bool missingProgram_ = false;
    QLabel* path_ = nullptr;
    QLabel* added_;
    QLabel* identity_;
};
