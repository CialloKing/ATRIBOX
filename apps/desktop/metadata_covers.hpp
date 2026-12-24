#pragma once

#include "application/batch_metadata.hpp"
#include "cover_preview.hpp"

#include <QCache>
#include <QComboBox>
#include <QPushButton>
#include <stop_token>

class MetadataCovers final : public QWidget
{
  public:
    MetadataCovers(const atri::Library& library, const atri::Metadata& info,
                   const atri::MetadataRequests& sources, bool related);
    ~MetadataCovers() override;

    void Reset();
    void SelectSaved(const QString& source);
    void Preview(const QString& label, const QString& url, bool canUse);

  private:
    void ShowLocal();
    void Load();
    void Display(const QImage& image);
    void Use();

    const atri::Library& library_;
    const atri::Metadata& info_;
    const atri::MetadataRequests& sources_;
    const bool related_;
    const QString directory_, id_;
    std::stop_source request_;
    QCache<QString, QImage> cache_;
    QImage selected_;
    CoverPreview current_, preview_;
    QComboBox choices_;
    QPushButton use_, retry_;
};
