#pragma once

#include "import.hpp"

struct BatchItem
{
    std::string title;
    std::string game;
    std::string edition;
    QString context;
    atri::Subjects confirmed;
    QString result;
    QImage cover;
    // 仅未改标题的扫描项允许按所选程序生成其他检索词。
    std::filesystem::path program;
    std::filesystem::path scanRoot;
    bool steam = false;
    bool preferSteam = false;
};

// 扫描只返回核对过的关联。已有作品补全在对话框中逐项确认和提交。
bool ReviewBatch(QWidget* parent, const atri::Library& library, std::vector<BatchItem>& items, bool fill,
                 const ImportSources& sources = ImportSources(), const std::string& quickSite = {});

// 仅排入刚刚成功新建、还没有展示封面的作品。逐张获取，避免整库图片同时驻留内存。
struct ImportCovers
{
    atri::Library library;
    ImportSources sources;
    std::function<void()> saved;
    QList<std::pair<std::string, std::int64_t>> games;
    void LoadNext(QWidget& owner, qsizetype index = 0) const;
};
