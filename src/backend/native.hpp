#pragma once

#include <string>

namespace kith::native {
struct BuildTimes {
    double parse = 0;
    double generate = 0;
    double link = 0;
};

enum class Platform { Linux, Windows };

bool buildExecutable(const std::string& irText, const std::string& runtimePath,
                     const std::string& outputPath, std::string& error, BuildTimes& times,
                     Platform platform);
}
