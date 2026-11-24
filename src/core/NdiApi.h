#pragma once
// NDI function table (dynamically loaded). Private to lpcore, only with LP_HAVE_NDI.
#if defined(LP_HAVE_NDI)
#include <Processing.NDI.Lib.h>

namespace lp::detail {
// The loaded and initialized NDI library, nullptr when unavailable (see lp::ndiStatus()).
const NDIlib_v6* ndiApi();
} // namespace lp::detail
#endif
