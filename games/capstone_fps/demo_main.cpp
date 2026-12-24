// games/capstone_fps/demo_main.cpp
// gedemo: verifies a recorded match by deterministic replay (M6-07).
#include "common/content.h"
#include "common/crash_reporting.h"
#include "net/demo.h"

#include <iostream>

int main(int argc, char** argv)
{
    try {
        capstone::installCrashReporting(argc, argv, "gedemo");
        std::filesystem::path contentPath = capstone::defaultContentPath(argv[0]);
        std::filesystem::path demo;
        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "--content" && i + 1 < argc) {
                contentPath = argv[++i];
            } else if (demo.empty()) {
                demo = arg;
            } else {
                throw std::invalid_argument("usage: gedemo [--content PAK] recording.gedemo");
            }
        }
        if (demo.empty()) {
            throw std::invalid_argument("usage: gedemo [--content PAK] recording.gedemo");
        }
        capstone::Content content(contentPath);
        const ge::net::PlaybackResult r = ge::net::playDemo(demo, content.loader());
        std::cout << "{\"frames\":" << r.frames << ",\"hash\":" << r.finalHash
                  << ",\"finished\":" << (r.finished ? "true" : "false") << "}" << '\n'
                  << std::flush;
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "gedemo: " << e.what() << '\n';
        return 1;
    }
}
