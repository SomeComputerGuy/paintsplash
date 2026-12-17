#include "fixed_seed.h"
#include <cstdlib>
namespace fixed_seed {
bool enabled() {
    static const bool on = enabled_value(getenv("PAINTSPLASH_TEST_FIXED_SEED"));
    return on;
}
}
