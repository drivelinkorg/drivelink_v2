#include "../cli/src/config_plan_report.hpp"
#include "drivelink/config_yaml.hpp"
#include <doctest.h>

using namespace drivelink;

TEST_CASE("config plan reports assignments only for a complete layout")
{
    const auto input = parseConfigYaml(R"yaml(version: 1
instances:
  drive:
    type: actuator.servo_pwm
    loop: main
    params: {pin: auto, ledc_timer: auto, min_us: 1000}
)yaml");
    REQUIRE(input);

    AllocationResult result;
    SUBCASE("optimal") { result.status = AllocationStatus::Optimal; }
    SUBCASE("feasible")
    {
        result.status = AllocationStatus::Feasible;
        result.diagnostics.push_back({{}, {}, "best validated layout", {}, {}, AllocationDiagnosticSeverity::Warning});
    }
    SUBCASE("infeasible")
    {
        result.status = AllocationStatus::Infeasible;
        result.diagnostics.push_back({{}, "instances.drive.params.pin", "pin is in use", "instances.other.params.pin",
                                      {.conflict = hwcaps::ConflictKind::PinConflict, .pin = 3}});
    }
    SUBCASE("exhausted") { result.status = AllocationStatus::Exhausted; }

    const bool solved = result.status == AllocationStatus::Optimal || result.status == AllocationStatus::Feasible;
    if (solved)
    {
        result.layouts.emplace(AllocationLayouts{*input, *input});
        auto &params = result.layouts->resolved.instances->at("drive").params;
        params.at("pin").value = uint64_t{3};
        params.at("ledc_timer").value = std::monostate{};
    }

    const auto report = cli::configPlanReport(*input, result);
    CHECK(report.error.has_value() == !solved);
    REQUIRE(report.data.at("assignments").size() == (solved ? 2 : 0));
    if (solved)
    {
        CHECK(report.data.at("assignments").at(0).at("value").is_null());
        CHECK(report.data.at("assignments").at(1).at("value") == 3);
        CHECK(report.text.find("instances.drive.params.pin = 3") != std::string::npos);
    }
    if (result.status == AllocationStatus::Optimal) { CHECK(report.data.at("status") == "optimal"); }
    if (result.status == AllocationStatus::Feasible)
    {
        CHECK(report.data.at("status") == "feasible");
        CHECK(report.data.at("diagnostics").at(0).at("severity") == "warning");
    }
    if (result.status == AllocationStatus::Infeasible)
    {
        CHECK(report.data.at("status") == "infeasible");
        CHECK(report.error->kind == ErrorKind::Usage);
        CHECK(report.data.at("diagnostics").at(0).at("resource").at("pin") == 3);
        CHECK(report.text.find("conflicts with instances.other.params.pin") != std::string::npos);
    }
    if (result.status == AllocationStatus::Exhausted)
    {
        CHECK(report.data.at("status") == "exhausted");
        CHECK(report.error->kind == ErrorKind::Timeout);
    }
}
