#pragma once
#include "drivelink/types.hpp"
#include "drivelink/update/index.hpp"
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Whether a package fits what is installed (distribution/design.md, §8). Pure: what it knows is passed in.
namespace drivelink::update {
struct InstalledApp
{
    std::string version;
    Speaks speaks; // ownSpeaks()
    System system;
};
struct InstalledAgent // of a remote device
{
    uint8_t agent = 0, core = 0; // the protocol versions it speaks
};
struct InstalledController
{
    uint16_t mcu = 0, board = 0;
    std::string version, image; // as it reports them; empty when unknown
    // What a link doesn't tell, as far as something else did.
    std::optional<uint8_t> flash_mb;
    std::optional<std::string> psram; // `octal`, `quad`, or empty for none
};
struct InstalledMain : InstalledController
{
    uint8_t core = 0; // 0 for one that doesn't answer over its link
    bool saved_layout = true; // false: nothing is lost with it
    std::optional<uint8_t> loader_boot_abi, layout_format, instances_format;
};
struct InstalledAux : InstalledController
{
    uint8_t instance = 0;
    bool exact_version = false; // false: `version` is only MAJOR.MINOR.PATCH, which is all an aux's HELLO has
    // How it is wired, which decides the image as much as the board does. Nothing for a bus that isn't known.
    std::optional<AuxBus> bus{};
};
struct Installed
{
    InstalledApp app;
    std::optional<InstalledAgent> agent;
    std::optional<InstalledMain> main; // none for a board that doesn't answer
    std::vector<InstalledAux> auxes;
};
InstalledMain installedMain(const DeviceInfo &info);
// Firmware for `built` reaches an aux on `wired`.
bool fitsBus(const AuxBus &wired, const AuxBus &built) noexcept;

// Firmware that could be installed.
struct Candidate
{
    PackageRecord record;
    bool local = false;                   // not from an index: needs an extra yes (distribution/D-11)
    std::optional<std::string> withdrawn{}; // the reason
};
// A package of an index, with its withdrawal. Nothing when the version has none of this name, or one that needs a
// newer DriveLink.
std::optional<Candidate> candidateOf(const IndexVersion &version, std::string_view name);
struct WantedAux
{
    uint8_t instance = 0;
    Candidate firmware;
};
// What is to be installed together.
struct Wanted
{
    std::optional<Candidate> main;
    std::vector<WantedAux> auxes;
};

enum class Verdict // in the order of how much they hold back
{
    Fits,
    FitsWithNote,
    NeedsFirst, // steps that belong to it
    Refused
};
enum class Reason
{
    // Refused
    OtherMcu,
    OtherBoard,
    OtherBus,
    OtherSystem,
    CoreNewer, // no app in the index can operate it
    CoreOlder,
    TooLittleFlash,
    OtherPsram,
    Withdrawn,
    NoMethod, // no way to install it here
    // Needs something first, in the order of the steps
    UpdateApp,
    RestartAgent,
    UpdateLoader,
    UpdateMain,
    UpdateAux,
    // Notes
    CoreMismatchAllowed, // the CLI's override
    CoreUnknown,
    ConfirmBoard,
    CableOnly,
    OtherImage,
    PsramUnknown,
    FlashUnknown,
    LoaderUnknown,
    SettingsLost,
    SettingsFormat,
    SettingsUnknown,
    OlderVersion,
    AuxOtherBuild,
    LocalFile,
    BoardsNeedUpdate,
    AgentNeedsRestart,
};
const char *verdictName(Verdict verdict) noexcept; // `fits`, `fits_with_note`, `needs_first`, `refused`
const char *reasonName(Reason reason) noexcept;    // `other_mcu`, ...

struct Finding
{
    Verdict level = Verdict::FitsWithNote;
    Reason reason = Reason::ConfirmBoard;
    std::string text;               // one sentence for the user
    std::optional<uint8_t> aux{};   // the instance, when it is about an aux
    std::string version{};          // of UpdateApp, UpdateMain, UpdateAux; for CoreOlder and CoreNewer what fits instead
};
struct Assessment
{
    Verdict verdict = Verdict::Fits;
    std::vector<Finding> findings;    // the refusals, then the steps in their order, then the notes
    std::vector<Method> main_methods; // those of its record that can work here
    std::vector<std::vector<Method>> aux_methods; // for each of Wanted::auxes
    const Finding *find(Reason reason) const;      // the first, or nullptr
};
struct AssessOptions
{
    // The index the candidates come from, for what fits instead. May be null.
    const Index *index = nullptr;
    // Lifts the refusal for another core version, and no other one (distribution/D-15).
    bool allow_core_mismatch = false;
    // The auxes that aren't part of it stay as they are, also when that blocks ARM: a note in place of a step
    // (distribution/D-DU4b-2).
    bool keep_auxes = false;
    // The H723's loader is installed with the app, so the one that it has doesn't matter.
    bool brings_loader = false;
};

// Throws std::invalid_argument when a package is in the wrong place: an app, or an aux's as the main's.
Assessment assess(const Installed &installed, const Wanted &wanted, const AssessOptions &options = {});
// The same for another version of the app itself.
Assessment assessApp(const Installed &installed, const Candidate &app);
} // namespace drivelink::update
