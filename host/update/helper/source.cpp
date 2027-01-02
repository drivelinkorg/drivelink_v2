#include "source.hpp"
#include "apt_keys.hpp"

drivelink::update::SystemSource helperSource()
{
    return {.release_key = drivelink::update::built_in::kAptKey, .main_key = drivelink::update::built_in::kAptMainKey};
}
