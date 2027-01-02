#pragma once
#include "drivelink/update/plan.hpp"
#include <filesystem>
#include <optional>

// Installations over a cable that began and didn't end well, one file for each board. A board that was cut may not say
// any more what it is.
namespace drivelink::update {
class KeptPlans
{
  public:
    explicit KeptPlans(std::filesystem::path folder) : m_folder(std::move(folder)) {}

    // Throws UpdateError(Storage).
    void keep(const KeptPlan &plan) const;
    // Nothing for a file that is missing, damaged or of another board: it is only a help.
    std::optional<KeptPlan> find(const std::string &board) const;
    void drop(const std::string &board) const noexcept;

  private:
    std::filesystem::path pathOf(const std::string &board) const;

    std::filesystem::path m_folder;
};
// A board's ID as the user may write it, `AA:BB:CC:DD:EE:FF` or without the colons, as FoundBoard::id. Empty for another text.
std::string boardId(std::string_view text);
// The FoundBoard::id that a device has on a cable.
std::string boardIdOf(const protocol::DeviceId &device);
} // namespace drivelink::update
