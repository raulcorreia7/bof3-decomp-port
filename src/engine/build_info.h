#pragma once

namespace engine
{

struct BuildInfo
{
    const char* version;
    const char* git_commit;
    const char* build_type;
    const char* compiler;
};

[[nodiscard]] const BuildInfo& GetBuildInfo() noexcept;

}
