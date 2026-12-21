/*
 * Venide unified launcher (`venide`).
 *
 * Dispatches `venide-acv` or `venide-acvd` living alongside this binary while
 * preserving a single entry point and shared environment/save configuration
 * (so Armored Core V -> Verdict Day save transfer works transparently).
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

struct GameEntry {
    const char* id;
    const char* title;
    const char* title_id;
    const char* binary_stem;
    const char* default_elf_rel;
};

constexpr GameEntry kGames[] = {
    { "acv",  "Armored Core V",              "BLUS30516", "venide-acv",  "games/acv/extracted/EBOOT.elf"  },
    { "acvd", "Armored Core: Verdict Day",   "BLUS31194", "venide-acvd", "games/acvd/extracted/EBOOT.elf" },
};

std::string binary_name(const char* stem)
{
#ifdef _WIN32
    return std::string(stem) + ".exe";
#else
    return std::string(stem);
#endif
}

const GameEntry* find_game(const char* id)
{
    for (const auto& g : kGames) {
        if (std::strcmp(g.id, id) == 0 || std::strcmp(g.title_id, id) == 0)
            return &g;
    }
    return nullptr;
}

void print_usage(const char* argv0, const fs::path& exe_dir)
{
    std::printf("Venide -- Armored Core V & Verdict Day Native PC Launcher\n\n");
    std::printf("Usage:\n");
    std::printf("  %s <acv|acvd> [path/to/EBOOT.elf] [extra args...]\n", argv0);
    std::printf("  %s --list\n\n", argv0);
    std::printf("Targets:\n");
    for (const auto& g : kGames) {
        fs::path bin = exe_dir / binary_name(g.binary_stem);
        const char* status = fs::exists(bin) ? "built" : "not built";
        std::printf("  %-6s %-28s (%s)  [%s]\n", g.id, g.title, g.title_id, status);
    }
}

}  // namespace

int main(int argc, char** argv)
{
    std::error_code ec;
    fs::path self_path = fs::weakly_canonical(fs::path(argv[0]), ec);
    fs::path exe_dir = self_path.has_parent_path() ? self_path.parent_path() : fs::current_path();

    if (argc < 2 || std::strcmp(argv[1], "-h") == 0 || std::strcmp(argv[1], "--help") == 0) {
        print_usage(argv[0], exe_dir);
        return argc < 2 ? 2 : 0;
    }

    if (std::strcmp(argv[1], "--list") == 0) {
        print_usage(argv[0], exe_dir);
        return 0;
    }

    const GameEntry* game = find_game(argv[1]);
    if (!game) {
        std::fprintf(stderr, "venide: unknown game '%s' (expected 'acv' or 'acvd')\n", argv[1]);
        return 2;
    }

    fs::path target_bin = exe_dir / binary_name(game->binary_stem);
    if (!fs::exists(target_bin)) {
        std::fprintf(stderr,
            "venide: %s is not built at %s\n"
            "Run: python3 scripts/build_venide.py build --game %s\n",
            game->binary_stem, target_bin.string().c_str(), game->id);
        return 1;
    }

    std::vector<std::string> child_args;
    child_args.push_back(target_bin.string());

    if (argc >= 3) {
        for (int i = 2; i < argc; ++i)
            child_args.emplace_back(argv[i]);
    } else {
        fs::path default_elf = fs::current_path() / game->default_elf_rel;
        if (!fs::exists(default_elf)) {
            std::fprintf(stderr,
                "venide: no EBOOT.elf passed and %s does not exist.\n"
                "Run: python3 scripts/build_venide.py decrypt --game %s\n",
                default_elf.string().c_str(), game->id);
            return 1;
        }
        child_args.push_back(default_elf.string());
    }

    std::vector<char*> c_argv;
    c_argv.reserve(child_args.size() + 1);
    for (auto& s : child_args)
        c_argv.push_back(s.data());
    c_argv.push_back(nullptr);

#ifdef _WIN32
    intptr_t rc = _spawnv(_P_WAIT, target_bin.string().c_str(), c_argv.data());
    return rc < 0 ? 1 : static_cast<int>(rc);
#else
    execv(target_bin.string().c_str(), c_argv.data());
    std::perror("venide: execv failed");
    return 127;
#endif
}
