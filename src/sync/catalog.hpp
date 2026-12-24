#pragma once
#include "sync/snapshots.hpp"
#include "sync/transfer.hpp"

namespace atri::sync
{
struct Catalog
{
    Main main;
    Archive archive;
    std::map<std::string, Names> published;
    Records files;
    Records games;
};

Catalog ReadCatalog(TransferStore& store, Diagnosis diagnosis = Diagnosis::None,
                    const std::string& modules = "all");
Json Summary(const Catalog& catalog, Diagnosis diagnosis);
void ImportFiles(TransferStore& store, const Catalog& catalog, const Mapping& mapping,
                 const save::Objects& objects, const std::string& selected);
Json MergeSaves(TransferStore& store, Catalog& catalog, const Mapping& mapping, const save::Objects& objects,
                const Records& local, int keep);
} // namespace atri::sync
