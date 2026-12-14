#include "config_plan_report.hpp"

#include <type_traits>

namespace cli
{
namespace
{
std::string_view statusName(AllocationStatus status)
{
    switch (status)
    {
    case AllocationStatus::Optimal: return "optimal";
    case AllocationStatus::Feasible: return "feasible";
    case AllocationStatus::Infeasible: return "infeasible";
    case AllocationStatus::Exhausted: return "exhausted";
    }
    return "unknown";
}

Json scalarJson(const ConfigScalar &value)
{
    return std::visit([](const auto &scalar) -> Json {
        if constexpr (std::is_same_v<std::decay_t<decltype(scalar)>, std::monostate>) { return nullptr; }
        else { return scalar; }
    }, value);
}
} // namespace

ConfigCommandResult configPlanReport(const DeviceConfig &input, const AllocationResult &allocation)
{
    const auto status = statusName(allocation.status);
    ConfigCommandResult report;
    report.data = {{"status", status}, {"work_used", allocation.work_used},
                   {"diagnostics", Json::array()}, {"assignments", Json::array()}};
    report.text = "Allocation status: " + std::string(status) + '\n';
    for (const auto &diag : allocation.diagnostics)
    {
        const bool warning = diag.severity == AllocationDiagnosticSeverity::Warning;
        auto &entry = report.data["diagnostics"].emplace_back(Json{
            {"severity", warning ? "warning" : "error"}, {"domain", diag.domain},
            {"path", diag.path}, {"message", diag.message}, {"competing_path", diag.competing_path},
        });
        if (!diag.resource.ok())
        {
            const auto &resource = diag.resource;
            entry["resource"] = {{"conflict", resource.conflict}, {"claim_index", resource.claim_index},
                                 {"pin", resource.pin}, {"peripheral", resource.peripheral},
                                 {"unit", resource.unit}, {"conflict_with_instance", resource.conflict_with_instance}};
        }
        report.text += warning ? "Warning: " : "Error: ";
        if (!diag.domain.empty()) { report.text += '[' + diag.domain + "] "; }
        if (!diag.path.empty()) { report.text += diag.path + ": "; }
        report.text += diag.message;
        if (!diag.competing_path.empty()) { report.text += " (conflicts with " + diag.competing_path + ')'; }
        report.text += '\n';
    }
    if (allocation.layouts && input.instances)
    {
        const auto &instances = *allocation.layouts->resolved.instances;
        for (const auto &[label, instance] : *input.instances)
        {
            for (const auto &[name, param] : instance.params)
            {
                const auto &resolved = instances.at(label).params.at(name).value;
                if (param.value == resolved) { continue; }
                const auto value = scalarJson(resolved);
                report.data["assignments"].push_back({{"path", param.path}, {"value", value}});
                report.text += param.path + " = " + value.dump() + '\n';
            }
        }
    }
    if (allocation.status == AllocationStatus::Infeasible)
    {
        report.error.emplace(ErrorKind::Usage, "no layout satisfies the allocation constraints");
    }
    else if (allocation.status == AllocationStatus::Exhausted)
    {
        report.error.emplace(ErrorKind::Timeout, "allocation search exhausted its work budget");
    }
    return report;
}
} // namespace cli
