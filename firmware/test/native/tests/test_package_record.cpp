// The version numbers in a package record are read from the source text by
// tools/package_record.py. This compares them with what the compiler sees.
#include "core/config_blob.hpp"
#include "drivelink/agent.hpp"
#include "drivelink/protocol/app_descriptor.hpp"
#include "drivelink/protocol/aux_link/frame.hpp"
#include "drivelink/protocol/core_codec.hpp"
#include "drivelink/protocol/diag_codec.hpp"
#include "package_record_versions.hpp"

#include "doctest.h"

TEST_CASE("the package record has the version numbers of the code")
{
    namespace p = drivelink::protocol;
    namespace record = package_record_versions;
    CHECK(record::k_core == p::core_wire::kVersion);
    CHECK(record::k_diag == p::diag_wire::kVersion);
    CHECK(record::k_aux_link == p::aux_link::kVersion);
    CHECK(record::k_app_descriptor == p::kAppDescriptorVersion);
    CHECK(record::k_agent == drivelink::agent::kVersion);
    CHECK(record::k_instances == core::kBlobFormat);
    CHECK(record::k_layout == core::kLayoutBlobFormat);
    CHECK(record::k_layout_legacy == core::kLegacyLayoutBlobFormat);
}
