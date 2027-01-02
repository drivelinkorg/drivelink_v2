#pragma once
#include "drivelink/update/error.hpp"
#include "drivelink/update/method.hpp"

// What the install methods share.
namespace drivelink::update {
inline const FileBytes &fileOf(const Job &job, std::string_view role)
{
    const auto *const file = job.firmware.file(role);
    if (!file) {
        throw UpdateError(Code::Package, "the package " + job.item.firmware.record.name + " has no file with the role " + std::string(role));
    }
    return *file;
}

inline bool stopped(const CancelCheck &cancelled) { return cancelled && cancelled(); }

// Reports only what changed.
class Reporter
{
  public:
    explicit Reporter(const Job &job) : m_job(job) {}
    void operator()(const char *phase, uint64_t done, uint64_t size)
    {
        if (m_job.progress && (m_phase != phase || m_done != done)) {
            m_phase = phase;
            m_done = done;
            m_job.progress({phase, done, size});
        }
    }

  private:
    const Job &m_job;
    std::string m_phase;
    uint64_t m_done = 0;
};
} // namespace drivelink::update
