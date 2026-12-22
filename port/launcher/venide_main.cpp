/*
 * Venide unified launcher (`venide`).
 *
 * Dispatches `venide-acv` or `venide-acvd` living alongside this binary while
 * preserving a single entry point, reading pc_settings.ini from the shared data
 * directory (Affogato Launcher / RecompLauncher / NEST), and sharing save
 * storage so Armored Core V -> Verdict Day save transfer works transparently.
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#ifdef _WIN32
#include <process.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

constexpr int kExitInvalidGame = 65;
constexpr int kExitMissingGame = 66;
constexpr int kExitUnsupportedCpu = 67;

struct GameEntry {
    const char* id;
    const char* title;
    const char* title_id;
    const char* binary_stem;
    const char* default_elf_rel;
    const char* setting_key;
};

constexpr GameEntry kGames[] = {
    { "acv",  "Armored Core V",            "BLUS30516", "venide-acv",  "games/acv/extracted/EBOOT.elf",  "game_acv"  },
    { "acvd", "Armored Core: Verdict Day", "BLUS31194", "venide-acvd", "games/acvd/extracted/EBOOT.elf", "game_acvd" },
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
    if (!id) return nullptr;
    for (const auto& g : kGames) {
        if (std::strcmp(g.id, id) == 0 || std::strcmp(g.title_id, id) == 0)
            return &g;
    }
    return nullptr;
}

std::string trim(const std::string& s)
{
    const char* ws = " \t\r\n";
    auto start = s.find_first_not_of(ws);
    if (start == std::string::npos) return {};
    auto end = s.find_last_not_of(ws);
    return s.substr(start, end - start + 1);
}

void set_env_default(const char* name, const char* value)
{
    if (!name || !value) return;
#ifdef _WIN32
    if (!std::getenv(name)) _putenv_s(name, value);
#else
    setenv(name, value, 0);
#endif
}

void set_env_force(const char* name, const char* value)
{
    if (!name || !value) return;
#ifdef _WIN32
    _putenv_s(name, value);
#else
    setenv(name, value, 1);
#endif
}

fs::path default_data_dir(const fs::path& exe_dir)
{
    if (const char* rl = std::getenv("RECOMPLAUNCHER_DATA"); rl && *rl)
        return fs::path(rl);
#ifdef _WIN32
    return exe_dir;
#else
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg)
        return fs::path(xdg) / "venide";
    if (const char* home = std::getenv("HOME"); home && *home)
        return fs::path(home) / ".local" / "share" / "venide";
    return exe_dir;
#endif
}

std::map<std::string, std::string> load_ini(const fs::path& path)
{
    std::map<std::string, std::string> values;
    std::ifstream in(path, std::ios::binary);
    if (!in) return values;
    std::string line;
    bool first = true;
    while (std::getline(in, line)) {
        if (first && line.size() >= 3 &&
            static_cast<unsigned char>(line[0]) == 0xEF &&
            static_cast<unsigned char>(line[1]) == 0xBB &&
            static_cast<unsigned char>(line[2]) == 0xBF) {
            line.erase(0, 3);
        }
        first = false;
        if (line.empty() || line[0] == '#') continue;
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = trim(line.substr(0, eq));
        if (!k.empty()) values[k] = trim(line.substr(eq + 1));
    }
    return values;
}

bool is_on(const std::string& v)
{
    return v == "on" || v == "1" || v == "true" || v == "yes";
}

void apply_settings_to_env(const std::map<std::string, std::string>& s)
{
    auto get = [&](const char* key) -> const std::string* {
        auto it = s.find(key);
        return it == s.end() ? nullptr : &it->second;
    };

    if (auto* res = get("resolution")) {
        if (*res == "720p")       { set_env_default("VENIDE_WINDOW_WIDTH", "1280"); set_env_default("VENIDE_WINDOW_HEIGHT", "720"); }
        else if (*res == "1080p") { set_env_default("VENIDE_WINDOW_WIDTH", "1920"); set_env_default("VENIDE_WINDOW_HEIGHT", "1080"); }
        else if (*res == "1440p") { set_env_default("VENIDE_WINDOW_WIDTH", "2560"); set_env_default("VENIDE_WINDOW_HEIGHT", "1440"); }
        else if (*res == "2160p") { set_env_default("VENIDE_WINDOW_WIDTH", "3840"); set_env_default("VENIDE_WINDOW_HEIGHT", "2160"); }
    }
    if (auto* scale = get("resolution_scale"); scale && !scale->empty())
        set_env_default("PS3RECOMP_RSX_RES_SCALE", scale->c_str());
    if (auto* thresh = get("resolution_scale_threshold"); thresh && !thresh->empty()) {
        int tv = std::atoi(thresh->c_str());
        if (tv > 0) set_env_default("PS3RECOMP_RSX_RES_SCALE_THRESHOLD", std::to_string(tv).c_str());
    }
    if (auto* fs_val = get("fullscreen"); fs_val && is_on(*fs_val))
        set_env_default("PS3RECOMP_FULLSCREEN", "1");
    if (auto* lim = get("fps_limit"); lim && !lim->empty())
        set_env_default("VENIDE_FPS_LIMIT", lim->c_str());
    if (auto* vs = get("vsync"); vs && !vs->empty())
        set_env_default("VENIDE_VSYNC", vs->c_str());
    if (auto* fp = get("flip_pacing"))
        set_env_default("PS3RECOMP_GCM_FLIP_PACING", is_on(*fp) ? "adaptive" : "0");
    if (auto* gs = get("guest_shaders"))
        set_env_default("PS3RECOMP_VK_GUEST_PROGRAMS", is_on(*gs) ? "1" : "0");
    if (auto* dp = get("direct_present"); dp && is_on(*dp))
        set_env_default("PS3RECOMP_VK_DIRECT_PRESENT", "1");
    if (auto* fps = get("fps_counter"); fps && is_on(*fps))
        set_env_default("PS3RECOMP_VK_FPS", "1");
    if (auto* aud = get("audio"); aud && !is_on(*aud))
        set_env_default("PS3_NO_AUDIO", "1");
    if (auto* mute = get("audio_mute"); mute && is_on(*mute))
        set_env_default("PS3_MUTE", "1");
    if (auto* buf = get("audio_buffer_ms")) {
        int ms = std::atoi(buf->c_str());
        if (ms > 0) set_env_default("PS3_AUDIO_BUF_MS", std::to_string(ms).c_str());
    }
    if (auto* kb = get("keyboard_pad"); kb && !is_on(*kb))
        set_env_default("PAD_NO_KEYBOARD", "1");
    if (auto* ml = get("mouse_look"))
        set_env_default("VENIDE_MOUSE_LOOK", is_on(*ml) ? "1" : "0");
    if (auto* mc = get("mouse_capture"); mc && !mc->empty())
        set_env_default("VENIDE_MOUSE_CAPTURE", mc->c_str());
    if (auto* ms = get("mouse_sensitivity"); ms && !ms->empty())
        set_env_default("VENIDE_MOUSE_SENS", ms->c_str());
    if (auto* ix = get("mouse_invert_x"))
        set_env_default("VENIDE_MOUSE_INVERT_X", is_on(*ix) ? "1" : "0");
    if (auto* iy = get("mouse_invert_y"))
        set_env_default("VENIDE_MOUSE_INVERT_Y", is_on(*iy) ? "1" : "0");
}

bool is_valid_ppc64_elf(const fs::path& elf_path)
{
    std::ifstream in(elf_path, std::ios::binary);
    unsigned char hdr[20] = {};
    if (!in.read(reinterpret_cast<char*>(hdr), sizeof(hdr)))
        return false;
    // 0x7F 'E' 'L' 'F', ELFCLASS64 (2), ELFDATA2MSB (2), EM_PPC64 (0x0015)
    return hdr[0] == 0x7F && hdr[1] == 'E' && hdr[2] == 'L' && hdr[3] == 'F' &&
           hdr[4] == 2 && hdr[5] == 2 && hdr[18] == 0x00 && hdr[19] == 0x15;
}

#ifdef _WIN32
// Runs a program and waits for it. _spawnv joins the arguments with spaces and
// quotes nothing, so each is quoted here (a path ends in no quote: its last
// backslashes are doubled).
int spawn_wait(std::vector<std::string> args)
{
    const std::string program = args[0];
    std::vector<char*> argv;
    for (auto& a : args) {
        const size_t slashes = a.size() - (a.find_last_not_of('\\') + 1);
        a = '"' + a + std::string(slashes, '\\') + '"';
        argv.push_back(a.data());
    }
    argv.push_back(nullptr);
    return static_cast<int>(_spawnv(_P_WAIT, program.c_str(), argv.data()));
}
#endif

// Opens the Affogato Launcher beside this program (a release) or in the source
// tree. Returns only when there is none, or on Windows after it closed.
int open_affogato(const fs::path& exe_dir, const fs::path& self, const fs::path& data_dir)
{
    std::vector<std::string> args;
#ifdef _WIN32
    // A Windows release carries Python itself (scripts/release.py).
    const fs::path packaged = exe_dir / "affogato" / "pythonw.exe";
    if (fs::exists(packaged)) args = { packaged.string(), (exe_dir / "affogato" / "affogato.py").string(), "--release" };
#else
    const fs::path packaged = exe_dir / "affogato" / "affogato";
    const fs::path source = exe_dir.parent_path() / "launcher" / "affogato.py";
    if (fs::exists(packaged)) args = { packaged.string(), "--release" };
    else if (fs::exists(source)) args = { "python3", source.string() };
#endif
    else return -1;
    for (const std::string& a : { std::string("--exe"), self.string(), std::string("--data"), data_dir.string() })
        args.push_back(a);
#ifdef _WIN32
    // Started from Explorer, the console is this program's own: close it, the launcher has a window.
    DWORD owners[2];
    if (GetConsoleProcessList(owners, 2) == 1) FreeConsole();
    return spawn_wait(args);
#else
    std::vector<char*> argv;
    for (auto& a : args) argv.push_back(a.data());
    argv.push_back(nullptr);
    execvp(argv[0], argv.data());
    std::perror("venide: could not start the Affogato Launcher");
    return -1;
#endif
}

void print_list_games(const fs::path& exe_dir)
{
    for (const auto& g : kGames) {
        fs::path bin = exe_dir / binary_name(g.binary_stem);
        int built = fs::exists(bin) ? 1 : 0;
        std::printf("%s\t%s\t%s\t%d\n", g.id, g.title_id, g.title, built);
    }
}

void print_usage(const char* argv0, const fs::path& exe_dir)
{
    std::printf("Venide -- Armored Core V & Verdict Day Native PC Launcher\n\n");
    std::printf("Usage:\n");
    std::printf("  %s <acv|acvd> [path/to/EBOOT.elf] [extra args...]\n", argv0);
    std::printf("  %s --title <acv|acvd> [--data DIR] [--vfs DIR] [--hdd0 DIR] [--eboot PATH] [--res-scale RES]\n", argv0);
    std::printf("  %s --list\n", argv0);
    std::printf("  %s --list-games\n\n", argv0);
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

    std::string game_id;
    std::string data_dir_arg;
    std::string vfs_arg;
    std::string hdd0_arg;
    std::string eboot_arg;
    std::string res_scale_arg;
    std::vector<std::string> extra_args;
    bool no_launcher = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        auto next_val = [&](const char* flag) -> std::string {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "venide: %s requires an argument\n", flag);
                std::exit(2);
            }
            return argv[++i];
        };

        if (arg == "-h" || arg == "--help") {
            print_usage(argv[0], exe_dir);
            return 0;
        } else if (arg == "--list") {
            print_usage(argv[0], exe_dir);
            return 0;
        } else if (arg == "--list-games") {
            print_list_games(exe_dir);
            return 0;
        } else if (arg == "--no-launcher") {
            no_launcher = true;
        } else if (arg == "--title" || arg == "--game") {
            game_id = next_val(arg.c_str());
        } else if (arg.rfind("--title=", 0) == 0) {
            game_id = arg.substr(8);
        } else if (arg == "--data") {
            data_dir_arg = next_val("--data");
        } else if (arg.rfind("--data=", 0) == 0) {
            data_dir_arg = arg.substr(7);
        } else if (arg == "--vfs" || arg == "--disc") {
            vfs_arg = next_val(arg.c_str());
        } else if (arg.rfind("--vfs=", 0) == 0) {
            vfs_arg = arg.substr(6);
        } else if (arg.rfind("--disc=", 0) == 0) {
            vfs_arg = arg.substr(7);
        } else if (arg == "--hdd0") {
            hdd0_arg = next_val("--hdd0");
        } else if (arg.rfind("--hdd0=", 0) == 0) {
            hdd0_arg = arg.substr(7);
        } else if (arg == "--eboot") {
            eboot_arg = next_val("--eboot");
        } else if (arg.rfind("--eboot=", 0) == 0) {
            eboot_arg = arg.substr(8);
        } else if (arg == "--res-scale") {
            res_scale_arg = next_val("--res-scale");
        } else if (arg.rfind("--res-scale=", 0) == 0) {
            res_scale_arg = arg.substr(12);
        } else if (game_id.empty() && !arg.empty() && arg[0] != '-') {
            game_id = arg;
        } else if (eboot_arg.empty() && !arg.empty() && arg[0] != '-') {
            eboot_arg = arg;
        } else {
            extra_args.push_back(arg);
        }
    }

    fs::path data_dir = data_dir_arg.empty() ? default_data_dir(exe_dir) : fs::path(data_dir_arg);
    if (game_id.empty() && !no_launcher) {
        const int rc = open_affogato(exe_dir, exe_dir / self_path.filename(), fs::absolute(data_dir));
        if (rc >= 0) return rc;
    }
    auto settings = load_ini(data_dir / "pc_settings.ini");

    if (game_id.empty()) {
        auto it = settings.find("last_game");
        if (it != settings.end()) game_id = it->second;
    }

    const GameEntry* game = find_game(game_id.c_str());
    if (!game) {
        if (game_id.empty()) print_usage(argv[0], exe_dir);
        else std::fprintf(stderr, "venide: unknown game '%s' (expected 'acv' or 'acvd')\n", game_id.c_str());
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

#if (defined(__x86_64__) || defined(__i386__)) && defined(__GNUC__)
    // The game executables are built with AVX2 and FMA; without them they would die on SIGILL.
    if (!__builtin_cpu_supports("avx2") || !__builtin_cpu_supports("fma")) {
        std::fprintf(stderr, "venide: this processor has no AVX2, which the game needs.\n");
        return kExitUnsupportedCpu;
    }
    // A release also carries an AVX-512 build (cmake/VenideGame.cmake's flags for it).
    const fs::path avx512_bin = exe_dir / binary_name((std::string(game->binary_stem) + "-avx512").c_str());
    if (__builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512vl") && __builtin_cpu_supports("avx512bw") &&
        __builtin_cpu_supports("avx512dq") && __builtin_cpu_supports("avx512vbmi") && fs::exists(avx512_bin))
        target_bin = avx512_bin;
#endif

    // Resolve EBOOT.elf path (explicit --eboot / positional arg -> repo games/<id>/extracted/EBOOT.elf)
    fs::path elf_path;
    if (!eboot_arg.empty()) {
        elf_path = fs::path(eboot_arg);
    } else {
        fs::path cwd_elf = fs::current_path() / game->default_elf_rel;
        fs::path parent_elf = exe_dir.parent_path() / game->default_elf_rel;
        if (fs::exists(cwd_elf)) elf_path = cwd_elf;
        else if (fs::exists(parent_elf)) elf_path = parent_elf;
        else elf_path = cwd_elf;
    }

    if (!fs::exists(elf_path)) {
        std::fprintf(stderr,
            "venide: EBOOT.elf not found at %s.\n"
            "Run: python3 scripts/build_venide.py decrypt --game %s\n",
            elf_path.string().c_str(), game->id);
        return kExitMissingGame;
    }

    if (!is_valid_ppc64_elf(elf_path)) {
        std::fprintf(stderr,
            "venide: %s is not a valid decrypted PS3 PPC64 ELF (EBOOT.elf).\n",
            elf_path.string().c_str());
        return kExitInvalidGame;
    }

    apply_settings_to_env(settings);
    if (!res_scale_arg.empty()) set_env_force("PS3RECOMP_RSX_RES_SCALE", res_scale_arg.c_str());
    set_env_default("VENIDE_SETTINGS_FILE", (data_dir / "pc_settings.ini").string().c_str());
    if (!vfs_arg.empty()) set_env_force("PS3_VFS_ROOT", vfs_arg.c_str());
    if (!hdd0_arg.empty()) set_env_force("PS3_HDD0_ROOT", hdd0_arg.c_str());
    if (!std::getenv("PS3_GAMEDATA_ROOT")) {
        fs::path saves = data_dir / "saves";
        fs::create_directories(saves, ec);
        set_env_default("PS3_GAMEDATA_ROOT", saves.string().c_str());
    }

    std::vector<std::string> child_args;
    child_args.push_back(target_bin.string());
    child_args.push_back(elf_path.string());
    for (const auto& a : extra_args) child_args.push_back(a);

#ifdef _WIN32
    const int rc = spawn_wait(child_args);
    return rc < 0 ? 1 : rc;
#else
    std::vector<char*> c_argv;
    c_argv.reserve(child_args.size() + 1);
    for (auto& s : child_args) c_argv.push_back(s.data());
    c_argv.push_back(nullptr);

    execv(target_bin.string().c_str(), c_argv.data());
    std::perror("venide: execv failed");
    return 127;
#endif
}
