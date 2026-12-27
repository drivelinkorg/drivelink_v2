// Firmware updates: the controller's own (OTA) and those of its aux controllers.
#include "commands.hpp"
#include "interrupt.hpp"
#include "drivelink/aux_update.hpp"
#include "drivelink/ota.hpp"
#include "drivelink/protocol/ota_image.hpp"
#include <algorithm>
#include <iostream>
namespace cli
{
namespace
{
// --- OTA, step by step (`ota-upload` runs the whole update) -----------------------

Json otaStatus(const Invocation &in) { in.count(0); return toJson(in.client.otaStatus()); }
Json otaAbort(const Invocation &in) { in.count(0); return Json{{"aborted",in.client.otaAbort().ok}}; }
Json otaConfirm(const Invocation &in) { in.count(0); return Json{{"confirmed",in.client.otaConfirm().ok}}; }
Json otaFinish(const Invocation &in) { in.count(0); return Json{{"finished",in.client.otaFinish().ok}}; }
Json otaBegin(const Invocation &in)
{
    in.count(2);const auto bytes=parseHex(in.args[2]);if (bytes.size()!=32) { usage("OTA SHA256 must be 32 bytes"); }
    protocol::Sha256Digest digest{};std::copy(bytes.begin(),bytes.end(),digest.begin());
    return {{"offset",in.client.otaBegin(in.id(1,protocol::kOtaSlotBytes),digest)}};
}
Json otaWrite(const Invocation &in)
{
    in.count(2);return {{"offset",in.client.otaWrite(in.id(1,protocol::kOtaSlotBytes),parseHex(in.args[2]))}};
}

// --- Aux controllers --------------------------------------------------------------

Json auxUpdateStatus(const Invocation &in) { in.count(0); return toJson(in.client.auxUpdateStatus()); }
Json auxUpdateAbort(const Invocation &in) { in.count(0); return Json{{"aborted",in.client.auxUpdateAbort().ok}}; }
// NODE: a running instance's label, or TYPE:INSTANCE.
protocol::aux_update::NodeRef auxNode(Client &client, const std::string &text)
{
    for (const auto &instance : client.instances(false))
    {
        if (instance.label == text ||
            std::to_string(instance.type) + ':' + std::to_string(instance.instance) == text)
        {
            return {instance.type, instance.instance};
        }
    }
    usage("no running instance " + text);
}
// An aux app's image. Refused before anything is touched when its version would block ARM.
AuxImage auxApp(Client &client, const std::string &path, const AuxUpdateOptions &options)
{
    auto image = loadAuxImage(path);
    if (!options.allow_version_mismatch && !auxVersionMatches(image, client.info()))
    {
        usage("the image is version " + image.version +
              ", not the main controller's; an aux of another version blocks ARM (--allow-version-mismatch)");
    }
    return image;
}
// Removes --allow-version-mismatch from the end of `args`.
AuxUpdateOptions auxOptions(std::vector<std::string> &args)
{
    AuxUpdateOptions options;
    if (args.back() == "--allow-version-mismatch")
    {
        options.allow_version_mismatch = true;
        args.pop_back();
    }
    return options;
}
// Run auxUpdate() or auxRecover() with its progress on stderr; the result as JSON.
template <class Job> Json runAux(const AuxImage &image, Job job)
{
    std::optional<protocol::defs::AuxUpdateState> state;
    uint32_t printed = 0;
    const auto start = std::chrono::steady_clock::now();
    const AuxUpdateProgress progress = [&](const AuxUpdateStatus &s) {
        const auto percent = 100U * uint64_t{s.programmed} / s.size;
        if (state != s.state || percent / 10 != printed / 10)
        {
            std::cerr << "aux " << auxUpdateStateName(s.state) << ' ' << percent << "%\n";
            state = s.state;
            printed = static_cast<uint32_t>(percent);
        }
        return !interrupted;
    };
    auto out = toJson(job(progress));
    out["version"] = image.version;
    out["image"] = std::string(image.target.imageName());
    out["elapsed_ms"] =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    return out;
}
Json updateAux(const Invocation &in)
{
    auto &client = in.client;
    auto args = in.args;
    const auto options = auxOptions(args);
    if (args.size() != 3) { usage("aux-update NODE IMAGE [--allow-version-mismatch]"); }
    const auto image = auxApp(client, args[2], options);
    const auto node = auxNode(client, args[1]);
    const InterruptScope interrupt;
    return runAux(image, [&](const auto &progress) { return auxUpdate(client, node, image, options, progress); });
}
// The aux's bootloader through its ROM bootloader, then its app if one is given.
Json recoverAux(const Invocation &in)
{
    auto &client = in.client;
    auto args = in.args;
    const auto options = auxOptions(args);
    if (args.size() != 3 && args.size() != 4)
    {
        usage("aux-recover NODE BOOT_IMAGE [APP_IMAGE] [--allow-version-mismatch]");
    }
    const auto boot = loadAuxImage(args[2]);
    if (!isAuxBootloader(boot)) { usage("BOOT_IMAGE is " + std::string(boot.target.imageName()) + ", not an aux bootloader"); }
    std::optional<AuxImage> app;
    if (args.size() == 4)
    {
        app = auxApp(client, args[3], options);
        if (isAuxBootloader(*app)) { usage("APP_IMAGE is an aux bootloader"); }
    }
    const auto node = auxNode(client, args[1]);
    const InterruptScope interrupt;
    Json out{{"bootloader",
              runAux(boot, [&](const auto &progress) { return auxRecover(client, node, boot, {}, progress); })}};
    if (app)
    {
        std::cerr << "aux bootloader recovered; updating its app\n";
        try
        {
            out["app"] = runAux(*app, [&](const auto &progress) { return auxUpdate(client, node, *app, options, progress); });
        }
        catch (Error &e)
        {
            e.setMessage(std::string(e.what()) + "; the bootloader is recovered: aux-update installs the app");
            throw;
        }
    }
    return out;
}

constexpr Command kCommands[] = {
    {"ota-status", otaStatus},
    {"ota-abort", otaAbort},
    {"ota-confirm", otaConfirm},
    {"ota-finish", otaFinish},
    {"ota-begin", otaBegin},
    {"ota-write", otaWrite},
    {"aux-update-status", auxUpdateStatus},
    {"aux-update-abort", auxUpdateAbort},
    {"aux-update", updateAux},
    {"aux-recover", recoverAux},
};
} // namespace
std::span<const Command> updateCommands() { return kCommands; }

Json upload(const std::vector<std::string> &args,const std::string &endpoint,const SessionOptions &options)
{
    if (args.size()<2) { usage("ota-upload IMAGE [--upload-only | --no-confirm] [--window 1..4]"); }
    bool upload_only=false,no_confirm=false;uint8_t window=4;
    for (size_t i=2;i<args.size();++i) {
        if (args[i]=="--upload-only" && !upload_only) { upload_only=true; }
        else if (args[i]=="--no-confirm" && !no_confirm) { no_confirm=true; }
        else if (args[i]=="--window" && i+1<args.size()) { window=static_cast<uint8_t>(parseUnsigned(args[++i],4)); }
        else { usage("unknown/repeated OTA option"); }
    }
    if ((upload_only && no_confirm) || !window) { usage("invalid OTA options"); }
    const auto image=loadOtaImage(args[1]);
    InterruptScope interrupt;unsigned last_percent=101;
    OtaUpdateOptions update;update.upload_only=upload_only;update.confirm=!no_confirm;update.window=window;
    update.warning=[](const std::string &warning) { std::cerr<<"Warning: "<<warning<<'\n'; };
    const auto result=otaUpdate(endpoint,options,image,update,[&](const OtaProgress &p) {
        const auto percent=100U*p.offset/p.size;
        if (percent/5!=last_percent/5) { std::cerr<<"OTA "<<percent<<"%\n";last_percent=percent; }
        return !interrupted;
    },[] { return interrupted!=0; });
    if (result.layout_invalid) {
        std::cerr<<"Warning: new image invalidated the saved layout; inspect diagnostics before ota-confirm or reboot to roll back\n";
    }
    auto output=toJson(result.status);output["rebooted"]=result.rebooted;output["confirmed"]=result.confirmed;
    if (result.layout_invalid) { output["layout_invalid"]=true; }
    if (!result.image_warning.empty()) { output["image_warning"]=result.image_warning; }
    return output;
}
} // namespace cli
