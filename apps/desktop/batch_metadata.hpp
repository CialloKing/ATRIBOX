#pragma once

#include "cover_preview.hpp"
#include "import.hpp"

#include <QCache>
#include <QCheckBox>
#include <QComboBox>
#include <QElapsedTimer>
#include <QLabel>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <deque>
#include <set>

struct BatchItem
{
    std::string title;
    std::string game;
    std::string edition;
    QString context;
    QStringList terms;
    bool allowPreselect = true;
    // 仅扫描的清单仍可批量检索，明确选过“仅本地添加”的行则保留决定。
    enum class Mode
    {
        Match,
        ScanOnly,
        LocalOnly
    };
    Mode mode = Mode::Match;
    QImage cover;
    // 仅未改标题的扫描项允许按所选程序生成其他检索词。
    std::filesystem::path program;
    std::filesystem::path scanRoot;
    bool steam = false;
    bool preferSteam = false;
};

class BatchReview final : public QWidget
{
  public:
    BatchReview(QWidget* parent, const atri::Library& library, std::vector<BatchItem>& items, bool fill,
                const ImportSources& sources, int resultColumn = 1);
    ~BatchReview() override;

    QTableWidget& Table()
    {
        return table_;
    }
    void Reset(int count);
    void ClearMatch(int row);
    void Preview();
    void Match(const QList<int>& rows, const QString& site);
    bool Ready(int row) const;
    const atri::Subjects& SubjectsFor(int row) const;
    std::function<void(int)> prepare;
    std::function<void(bool)> busyChanged;
    std::function<void()> closeRequested;

  private:
    struct Row;
    int resultColumn_;
    QList<int> active_;
    QVBoxLayout* detail_;
    int shown_ = -1;
    void Inspect(int index);
    void InspectPage(int first);
    void Start(bool retry);
    void PrepareTerms(int i);
    bool TryNextTerm(int i);
    void Next();
    void Finish(int index);
    void ClearPreview();
    void Apply();
    void Busy(bool busy);
    void Cancel();
    void ResultText(int i, const QString& text);
    atri::Library library_;
    std::vector<BatchItem>& items_;
    std::vector<Row> rows_;
    bool fill_;
    bool quick_ = false;
    ImportSources sources_;
    atri::SourceOrder order_;
    std::set<std::string> fields_;
    std::vector<std::string> sites_;
    std::deque<std::pair<int, int>> queue_;
    std::size_t total_ = 0;
    QElapsedTimer elapsed_;
    QTimer clock_;
    QLabel counter_;
    void UpdateCounter()
    {
        counter_.setText(QString("%1 / %2  ·  %3 s")
                             .arg(total_ - queue_.size())
                             .arg(total_)
                             .arg(elapsed_.elapsed() / 1000.0, 0, 'f', 1));
    }
    unsigned generation_ = 0, imageRequest_ = 0;
    bool writing_ = false;
    QMenu menu_;
    QPushButton sitesButton_, start_, retry_, stop_, apply_;
    // 父控件先构造，确保栈上的子控件先于父控件析构。
    QWidget options_;
    QCheckBox missing_;
    QTableWidget table_;
    QLabel progress_;
    // 同一窗口的所有下拉框共用少量原图，避免选中候选时再下载一遍。
    QCache<QString, QImage> candidateImages_;
    CoverPreview cover_;
    QPlainTextEdit preview_;
};

void ReviewBatch(QWidget* parent, const atri::Library& library, std::vector<BatchItem>& items,
                 const ImportSources& sources);

// 仅排入刚刚成功新建、还没有展示封面的作品。逐张获取，避免整库图片同时驻留内存。
struct ImportCovers
{
    atri::Library library;
    ImportSources sources;
    std::function<void()> saved;
    QList<std::pair<std::string, std::int64_t>> games;
    void LoadNext(QWidget& owner, qsizetype index = 0) const;
};
