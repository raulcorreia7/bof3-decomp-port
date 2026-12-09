#include "engine/build_info.h"

#ifndef BOF3_VERSION
#define BOF3_VERSION "0.0.0"
#endif

#ifndef BOF3_GIT_COMMIT
#define BOF3_GIT_COMMIT "unknown"
#endif

#ifndef BOF3_BUILD_TYPE
#define BOF3_BUILD_TYPE "unknown"
#endif

#ifndef BOF3_COMPILER
#define BOF3_COMPILER "unknown"
#endif

namespace engine
{

const BuildInfo& GetBuildInfo() noexcept
{
    static constexpr BuildInfo kInfo{
        .version = BOF3_VERSION,
        .git_commit = BOF3_GIT_COMMIT,
        .build_type = BOF3_BUILD_TYPE,
        .compiler = BOF3_COMPILER,
    };
    return kInfo;
}

}
