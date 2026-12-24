#include "core/formats.hpp"
#include "runtime.hpp"
#include <algorithm>
#include <charconv>
#include <iostream>

namespace atri::cli
{
namespace
{
void Page(Json& data, const Json& options, Json& meta)
{
    if (options.contains("filter"))
    {
        const auto filter = options.at("filter").get<std::string>();
        const auto sep = filter.find('=');
        if (!sep || sep == std::string::npos)
        {
            throw Error(2, "INVALID_FILTER", "请使用 field=value");
        }
        const auto field = filter.substr(0, sep), expected = filter.substr(sep + 1);
        data.erase(std::remove_if(data.begin(), data.end(),
                                  [&](const Json& row)
                                  {
                                      if (!row.contains(field))
                                      {
                                          return true;
                                      }
                                      const auto& value = row.at(field);
                                      return (value.is_string() ? value.get<std::string>() : value.dump()) !=
                                             expected;
                                  }),
                   data.end());
    }
    if (options.contains("sort") && !data.empty())
    {
        auto field = options.at("sort").get<std::string>();
        const bool descending = field.starts_with("-");
        if (descending)
        {
            field.erase(0, 1);
        }
        if (std::ranges::any_of(data,
                                [&](const Json& row)
                                {
                                    return !row.contains(field);
                                }))
        {
            throw Error(2, "INVALID_SORT", "排序字段不存在");
        }
        std::stable_sort(data.begin(), data.end(),
                         [&](const Json& a, const Json& b)
                         {
                             return descending ? a.at(field) > b.at(field) : a.at(field) < b.at(field);
                         });
    }
    const auto cursor = options.value("cursor", "0");
    std::size_t start = 0;
    const auto end = cursor.data() + cursor.size();
    const auto parsed = std::from_chars(cursor.data(), end, start);
    if (parsed.ec != std::errc() || parsed.ptr != end || (start && start >= data.size()))
    {
        throw Error(2, "INVALID_CURSOR", "分页游标无效");
    }
    const auto count = std::min(data.size() - start, options.value("limit", data.size()));
    meta["next_cursor"] = nullptr;
    if (start + count < data.size())
    {
        meta["next_cursor"] = std::to_string(start + count);
    }
    data.erase(data.begin() + start + count, data.end());
    data.erase(data.begin(), data.begin() + start);
    meta["count"] = count;
}

void Project(Json& value, const Json& fields)
{
    auto output = Json::object();
    for (const auto& field : fields)
    {
        const auto& key = field.get_ref<const std::string&>();
        if (value.contains(key) && !output.contains(key))
        {
            output[key] = std::move(value.at(key));
        }
    }
    value = std::move(output);
}
} // namespace

Reply Failure(const Error& error)
{
    Json response;
    response["schema_version"] = cli_schema_version;
    response["ok"] = false;
    auto& details = response["error"];
    details["code"] = error.code;
    details["message"] = error.message;
    details["retryable"] = error.retryable;
    details["exit_code"] = error.exit_code;
    return Reply(error.exit_code, std::move(response));
}

Reply Success(Json data, const Json& options)
{
    if (data.is_object() && data.contains("items") && data.contains("failed") && data.at("failed") != 0)
    {
        const auto& items = data.at("items");
        const bool partial = data.at("failed") != items.size();
        const int code = partial ? 12 : items.front().at("error").at("exit_code").get<int>();
        const bool retryable =
            std::ranges::any_of(items,
                                [](const Json& item)
                                {
                                    return !item.at("ok") && item.at("error").at("retryable");
                                });
        std::string message = partial ? "部分操作未完成，请查看逐项结果。" : "全部操作失败，请查看逐项结果。";
        for (const auto& item : items)
        {
            if (!item.at("ok") && item.at("error").contains("message"))
            {
                const auto& error = item.at("error");
                message += " 首个错误 [" + error.at("code").get<std::string>() + "] " +
                           error.at("message").get<std::string>();
                break;
            }
        }
        auto reply =
            Failure(Error(code, partial ? "PARTIAL_SUCCESS" : "BATCH_FAILED", std::move(message), retryable));
        reply.body["error"]["details"] = std::move(data);
        return reply;
    }
    Json response;
    response["schema_version"] = cli_schema_version;
    response["ok"] = true;
    if (data.is_array())
    {
        Page(data, options, response["meta"]);
    }
    if (options.contains("fields"))
    {
        if (data.is_array())
        {
            for (auto& item : data)
            {
                Project(item, options.at("fields"));
            }
        }
        else
        {
            Project(data, options.at("fields"));
        }
    }
    response["data"] = std::move(data);
    return Reply(0, std::move(response));
}

int Print(const Reply& reply, bool json, bool lines, bool quiet)
{
    const auto& body = reply.body;
    if (reply.code && !json && !lines && !body.at("error").contains("details"))
    {
        const auto& error = body.at("error");
        std::cerr << error.at("code").get<std::string>() << "  " << error.at("message").get<std::string>()
                  << '\n';
    }
    else if (lines && !reply.code && body.at("data").is_array())
    {
        for (const auto& row : body.at("data"))
        {
            std::cout << row.dump() << '\n';
        }
    }
    else if (json || lines || reply.code)
    {
        std::cout << body.dump(-1, ' ', false, Json::error_handler_t::replace) << '\n';
    }
    else if (!quiet)
    {
        const auto& data = body.at("data");
        if (data.is_array() &&
            (data.empty() || (data.front().contains("title") && data.front().contains("status") &&
                              data.front().contains("id"))))
        {
            for (const auto& row : data)
            {
                std::cout << row.at("id").get<std::string>() << '\t' << row.at("status").get<std::string>()
                          << '\t' << row.at("title").get<std::string>() << '\n';
            }
        }
        else
        {
            std::cout << data.dump(2) << '\n';
        }
    }
    return reply.code;
}
} // namespace atri::cli
