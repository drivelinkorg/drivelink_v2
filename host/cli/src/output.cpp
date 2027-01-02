#include "output.hpp"
#include <iostream>
namespace cli
{
void usage(const std::string &message)
{
    throw Error(ErrorKind::Usage, message);
}
void readable(const Json &j, const std::string &prefix)
{
    if (j.is_object())
    {
        for (auto it = j.begin(); it != j.end(); ++it)
        {
            if (it.value().is_structured())
            {
                std::cout << prefix << it.key() << ":\n";
                readable(it.value(), prefix + "  ");
            }
            else
            {
                std::cout << prefix << it.key() << ": "
                          << (it.value().is_string() ? it.value().get<std::string>() : it.value().dump())
                          << '\n';
            }
        }
    }
    else if (j.is_array())
    {
        if (j.empty())
        {
            std::cout << prefix << "(empty)\n";
        }
        for (size_t i = 0; i < j.size(); ++i)
        {
            std::cout << prefix << '[' << i << "]\n";
            readable(j[i], prefix + "  ");
        }
    }
    else
    {
        std::cout << prefix << j.dump() << '\n';
    }
}
void emit(const Json &j, bool json, const Json &diag)
{
    if (json)
    {
        Json envelope{{"ok", true}, {"data", j}};
        if (!diag.empty()) { envelope["diag"] = diag; }
        std::cout << envelope.dump() << std::endl;
    }
    else
    {
        readable(j);
    }
}
std::filesystem::path localPath(const std::string &utf8)
{
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}
std::string shownPath(const std::filesystem::path &path)
{
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}
int exitCode(const Error &error)
{
    switch (error.kind)
    {
    case ErrorKind::Usage: return 2;
    case ErrorKind::Connection: return 3;
    case ErrorKind::Timeout: return 4;
    case ErrorKind::Rejected: return 5;
    case ErrorKind::Protocol:
    case ErrorKind::Cancelled: return 6;
    }
    return 6;
}
Json errorJson(const Error &error, int code)
{
    Json out{{"ok", false}, {"error", error.what()}, {"exit_code", code}, {"result", error.result},
             {"detail", error.detail}};
    if (error.outcome_unknown) { out["outcome_unknown"] = true; }
    return out;
}
} // namespace cli
