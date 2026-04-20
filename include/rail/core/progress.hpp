#pragma once

#include <string>
#include <utility>
#include <vector>

namespace rail::core::progress
{
    inline bool shouldShow()
    {
        return false;
    }

    inline void redraw() {}

    inline void setProjectFiles(std::vector<std::string>) {}

    inline void setStage(int, std::string) {}

    inline void clear() {}
}
