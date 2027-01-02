#include "drivelink/update/cache.hpp"
#include "drivelink/update/channel.hpp"
#include "drivelink/update/error.hpp"
#include "drivelink/update/package.hpp"
#include "drivelink/update/updater.hpp"
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>

// Public-API consumer of drivelink/update/, for update_integration.py. It prints one line of JSON: a test
// protocol, not the CLI's output. Unlike a shipped program it takes plain http from this PC.
namespace {
using namespace drivelink::update;
using Json = nlohmann::json;
constexpr const char *kUsage =
    "update_probe [--NAME VALUE ...] COMMAND\n"
    "  fetch URL SIZE SHA256 FOLDER      a download into a cache (--limit, --attempts, --pause, --free, --cancel-at)\n"
    "  get URL MAX                       one file, not kept\n"
    "  refresh CHANNEL URL FOLDER KEYS   the index of a channel\n"
    "  last CHANNEL FOLDER KEYS          the kept index\n"
    "  records FILE                      a JSON list of texts: what parseRecord says to each\n"
    "  package ZIP [RECORD]              a firmware package\n"
    "  last-check ENDPOINT               Updater::run() for another device and for this one, with a method that writes nothing\n"
    "--http 0 refuses plain http, --stall MS and --connect MS are its time limits.\n";

std::string slurp(const std::string &path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        throw std::runtime_error("can't read " + path);
    }
    return {std::istreambuf_iterator<char>(file), {}};
}

// Says that it ran.
class Nothing final : public UpdateMethod
{
  public:
    explicit Nothing(bool &ran) : m_ran(ran) {}
    Method id() const override { return Method::Ota; }
    Step plan(const Item &) const override { return {}; }
    std::string run(const Job &) const override
    {
        m_ran = true;
        return "ran";
    }
    std::string afterFailure(const Item &) const override { return "x"; }

  private:
    bool &m_ran;
};

class Probe
{
  public:
    Probe(std::map<std::string, std::string> options, std::vector<std::string> arguments)
        : m_options(std::move(options)), m_arguments(std::move(arguments))
    {
        m_http.plain_http_to_this_pc = option("http", 1) != 0;
        m_http.stall = std::chrono::milliseconds(option("stall", 20000));
        m_http.connect = std::chrono::milliseconds(option("connect", 15000));
    }

    Json run()
    {
        const auto &command = m_arguments.at(0);
        if (command == "fetch") {
            return fetch();
        }
        if (command == "get") {
            return get();
        }
        if (command == "refresh") {
            return shown(store(3, 4).refresh(channel(), m_arguments.at(2)));
        }
        if (command == "last") {
            const auto index = store(2, 3).last(channel());
            return index ? shown(*index) : Json{{"sequence", nullptr}};
        }
        if (command == "records") {
            return records();
        }
        if (command == "package") {
            return package();
        }
        if (command == "last-check") {
            return lastCheck();
        }
        throw std::runtime_error(kUsage);
    }

  private:
    uint64_t option(const std::string &name, uint64_t otherwise) const
    {
        const auto found = m_options.find(name);
        return found == m_options.end() ? otherwise : std::stoull(found->second);
    }
    Channel channel() const { return channelFromName(m_arguments.at(1)).value(); }
    ChannelStore store(size_t folder, size_t keys) const
    {
        return ChannelStore(m_arguments.at(folder), parseKeys(slurp(m_arguments.at(keys))), m_http);
    }
    static Json shown(const Index &index)
    {
        return {{"sequence", index.sequence}, {"versions", index.versions.size()}, {"spare_key", index.spare_key}};
    }

    Json fetch() const
    {
        Download download{"file", m_arguments.at(1), static_cast<uint32_t>(std::stoul(m_arguments.at(2))), {}};
        const auto &hex = m_arguments.at(3);
        for (size_t i = 0; i < download.sha256.size(); ++i) {
            download.sha256[i] = static_cast<uint8_t>(std::stoi(hex.substr(2 * i, 2), nullptr, 16));
        }
        CacheOptions options;
        options.limit = option("limit", options.limit);
        options.attempts = static_cast<int>(option("attempts", 3));
        options.pause = std::chrono::milliseconds(option("pause", 20));
        options.http = m_http;
        if (const auto free = option("free", 0); free != 0) {
            options.free_space = [free](const std::filesystem::path &) { return free; };
        }
        const auto cancel_at = option("cancel-at", UINT64_MAX);
        uint64_t reached = 0;
        const Cache cache(m_arguments.at(4), options);
        const auto path = cache.fetch(download, [&reached](uint64_t done, uint64_t) { reached = done; },
                                      [&reached, cancel_at] { return reached >= cancel_at; });
        return {{"path", path.string()}, {"read", cache.read(download).size()}};
    }

    Json get() const
    {
        uint64_t size = 0;
        httpGet({m_arguments.at(1), 0, std::stoull(m_arguments.at(2))},
                {[](uint64_t) {}, [&size](std::span<const uint8_t> bytes) { size += bytes.size(); }}, m_http);
        return {{"size", size}};
    }

    Json records() const
    {
        auto results = Json::array();
        for (const auto &text : Json::parse(slurp(m_arguments.at(1)))) {
            try {
                (void)parseRecord(text.get<std::string>());
                results.push_back("ok");
            } catch (const UpdateError &error) {
                results.push_back(codeName(error.code));
            }
        }
        return {{"results", results}};
    }

    Json package() const
    {
        const auto zip = slurp(m_arguments.at(1));
        std::optional<PackageRecord> expected;
        if (m_arguments.size() > 2) {
            expected = parseRecord(slurp(m_arguments.at(2)));
        }
        const auto package = openPackage({reinterpret_cast<const uint8_t *>(zip.data()), zip.size()},
                                         expected ? &*expected : nullptr);
        Json files;
        for (const auto &[name, bytes] : package.files) {
            files[name] = bytes.size();
        }
        return {{"name", package.record.name}, {"files", files}};
    }

    Json lastCheck() const
    {
        const Link link{m_arguments.at(1), {}};
        Plan plan;
        {
            drivelink::Session session(link.endpoint, link.options);
            drivelink::Client client(session);
            plan.device = client.info().device_id;
        }
        plan.items.push_back({});
        plan.steps.push_back({.kind = StepKind::Install, .text = "x", .method = Method::Ota, .item = 0});
        bool ran = false;
        const std::array<std::unique_ptr<const UpdateMethod>, 1> methods{std::make_unique<Nothing>(ran)};
        const Updater updater(ownApp("0.0.0"), {}, {}, methods);
        const auto outcome = [&](const Plan &given) -> std::string {
            ran = false;
            try {
                (void)updater.run(given, std::vector<FirmwarePackage>(1), link, {});
            } catch (const UpdateError &error) {
                return ran ? "ran" : codeName(error.code);
            }
            return ran ? "ran" : "nothing";
        };
        auto other = plan;
        other.device = {1, 2, 3};
        return {{"other", outcome(other)}, {"same", outcome(plan)}};
    }

    std::map<std::string, std::string> m_options;
    std::vector<std::string> m_arguments;
    HttpOptions m_http;
};
} // namespace

int main(int argc, char **argv)
{
    std::map<std::string, std::string> options;
    int at = 1;
    for (; at + 1 < argc && std::string_view(argv[at]).starts_with("--"); at += 2) {
        options[argv[at] + 2] = argv[at + 1];
    }
    if (at >= argc) {
        std::cerr << kUsage;
        return 2;
    }
    try {
        std::cout << Probe(std::move(options), {argv + at, argv + argc}).run().dump() << '\n';
        return 0;
    } catch (const UpdateError &error) {
        std::cout << Json{{"error", codeName(error.code)}, {"text", error.what()}, {"status", error.http_status}}.dump() << '\n';
        return 1;
    } catch (const std::exception &error) {
        std::cerr << "update_probe: " << error.what() << '\n';
        return 2;
    }
}
