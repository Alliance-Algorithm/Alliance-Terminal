#include <cstdio>
#include <string_view>

#ifndef TERMINAL_NODE_VERSION
# define TERMINAL_NODE_VERSION "1.0.0"
#endif

namespace {

void print_usage(const char* argv0) {
    std::printf(
        "Usage: %s [options]\n"
        "\n"
        "  --version    print version and exit\n"
        "  --help       show this help message\n"
        "\n"
        "Alliance-Terminal communication & recording daemon (M0 skeleton).\n",
        argv0);
}

} // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg{argv[i]};
        if (arg == "--version") {
            std::printf("terminal-node %s\n", TERMINAL_NODE_VERSION);
            return 0;
        }
        if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            return 0;
        }
        std::fprintf(stderr, "unknown option: %s\n", argv[i]);
        print_usage(argv[0]);
        return 2;
    }

    std::printf("terminal-node %s (M0 skeleton ready)\n", TERMINAL_NODE_VERSION);
    return 0;
}
