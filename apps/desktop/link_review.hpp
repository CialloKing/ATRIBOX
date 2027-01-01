#pragma once

#include "import.hpp"

#include <QDialog>
#include <QSet>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QVBoxLayout;

class LinkReview : public QDialog
{
  public:
    LinkReview(QWidget* parent, const ImportSources& sources, const atri::SourceOrder& order,
               const atri::Subject& selected, const QImage& image, const QString& title, bool manual,
               const QString& settingsFile);
    void Update(const QString& progress, const QSet<QString>& available, const atri::Subjects& hits);
    atri::Subjects Confirmed() const;
    std::string Title() const;
    QImage cover;

  private:
    void AddSite(const std::string& site, atri::Subjects choices);
    void Preview();
    void ShowCover(const std::string& url);

    ImportSources sources_;
    atri::SourceOrder order_;
    atri::Subject selected_;
    QImage original_;
    QString originalTitle_;
    QSet<QString> shown_;
    std::map<std::string, atri::Subject> confirmed_;
    std::string url_;
    unsigned request_ = 0;
    QVBoxLayout* sites_;
    QLabel *progress_, *art_;
    QLineEdit* title_;
    QPlainTextEdit* preview_;
    QPushButton *save_, *skip_;
};
