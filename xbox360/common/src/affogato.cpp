// Affogato: the launcher and the in-game settings panel (F9). The look is the menu screen of
// Armored Core V: a monitor in a dark steel bezel, teal rows and red actions.

#include "affogato.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <span>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

#include <imgui.h>

#include <rex/filesystem/file_system_factory.h>
#include <rex/filesystem/stfs.h>
#include <rex/hid/input_system.h>
#include <rex/kernel/title_paths.h>
#include <rex/platform/file.h>
#include <rex/platform/process.h>
#include <rex/settings_registry.h>
#include <rex/ui/ui_system.h>

#include "game.h"

namespace affogato {
namespace {

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"  // C++ gets #embed in C++26.
constexpr unsigned char kFontData[] = {
#embed "../fonts/rajdhani-600.ttf"
};
#pragma clang diagnostic pop

constexpr Game kGame = kGames[game::kIndex], kOtherGame = kGames[1 - game::kIndex];

using Clock = std::chrono::steady_clock;

rex::app::TitleApp* g_app = nullptr;
ImFont* g_font = nullptr;
bool g_launcher_open = false;
// When the panel was last drawn. The SDK does not report that F9 hid it.
std::atomic<Clock::time_point> g_panel_drawn = Clock::time_point{};

// ---------------------------------------------------------------------------------- Settings

struct Choice {
  const char* label;
  const char* values;  // One for all settings of the row, or one for each, separated by spaces.
};

struct Row {
  const char* label;
  const char* help;
  std::vector<const char*> settings;
  std::vector<Choice> choices;
  int normal;  // The choice that RESET goes back to.
};

struct Tab {
  const char* title;
  std::vector<Row> rows;
};

const std::vector<Tab>& Tabs() {
  static const std::vector<Choice> on_off = {{"Off", "false"}, {"On", "true"}};
  static const std::vector<Choice> deadzone = {{"Off", "0"},    {"5%", "0.05"}, {"10%", "0.1"},
                                               {"15%", "0.15"}, {"20%", "0.2"}, {"30%", "0.3"}};
  static const std::vector<Choice> languages = [] {
    std::vector<Choice> all;
    for (const auto& [name, id] : game::kLanguages) all.push_back({name, id});
    return all;
  }();
  static const std::vector<Tab> tabs = {
      {"Display",
       {{"Render resolution",
         "The resolution the game draws at. Higher is sharper and needs a faster graphics card. "
         "4K needs about 5 GB of video memory. Applies when the game starts.",
         {"gpu.resolution_scale_x", "gpu.resolution_scale_y"},
         {{"720p (native)", "1"}, {"1440p", "2"}, {"4K", "3"}, {"5K", "4"}},
         0},
        {"Fullscreen", "Fill the screen, or play in a window.", {"ui.fullscreen"}, on_off, 1},
        {"Window size",
         "The size of the window when fullscreen is off.",
         {"ui.window_width", "ui.window_height"},
         {{"1280x720", "0"}, {"1920x1080", "1920 1080"}, {"2560x1440", "2560 1440"}, {"3840x2160", "3840 2160"}},
         0},
        {"Frame rate",
         "How many frames the game shows each second in a mission. The game keeps its speed at every "
         "rate. VSync also limits it to the rate of your screen.",
         {"acv.frame_rate"},
         {{"30 (original)", "30"}, {"60", "60"}, {"90", "90"}, {"120", "120"}, {"144", "144"}, {"165", "165"},
          {"240", "240"}, {"No limit", "0"}},
         0},
        {"Aspect ratio",
         "Shows more to the left and right in missions on an ultrawide screen. Menus and movies stay 16:9.",
         {"acv.aspect_ratio"},
         {{"16:9", "16:9"}, {"21:9 (2560x1080)", "64:27"}, {"21:9 (3440x1440)", "43:18"}, {"32:9", "32:9"}},
         0},
        {"Antialiasing",
         "Smooths jagged edges, and makes the picture a little softer. Applies when the game starts.",
         {"gpu.xenos.swap_post_effect"},
         {{"Off", "none"}, {"FXAA", "fxaa"}, {"FXAA high", "fxaa_extreme"}},
         0},
        {"Texture filter",
         "Keeps the ground and walls sharp at a distance.",
         {"gpu.anisotropic_override"},
         {{"As the game", "-1"}, {"Off", "0"}, {"2x", "2"}, {"4x", "3"}, {"8x", "4"}, {"16x", "5"}},
         3},
        {"VSync", "Shows only whole frames. Turn it off if you have a VRR screen.", {"gpu.vsync"}, on_off, 1}}},
      {"Audio",
       {{"Volume",
         "How loud the game is.",
         {"apu.gain"},
         {{"0%", "0"}, {"10%", "0.1"}, {"20%", "0.2"}, {"30%", "0.3"}, {"40%", "0.4"}, {"50%", "0.5"},
          {"60%", "0.6"}, {"70%", "0.7"}, {"80%", "0.8"}, {"90%", "0.9"}, {"100%", "1"}},
         10},
        {"Mute in background", "No sound while another window is in front.", {"apu.mute_unfocused"}, on_off, 0},
        {"Sound buffer",
         "Raise it if the sound has gaps. A bigger buffer adds a little sound delay.",
         {"apu.max_queued_frames"},
         {{"Normal", "12"}, {"Large", "24"}, {"Largest", "48"}},
         0}}},
      {"Controls",
       {{"Vibration", "Let the game vibrate the controller.", {"hid.vibration"}, on_off, 1},
        {"Left stick deadzone", "Raise it if the AC moves on its own.", {"hid.left_stick_deadzone"}, deadzone, 0},
        {"Right stick deadzone", "Raise it if the view moves on its own.", {"hid.right_stick_deadzone"}, deadzone, 0},
        {"Keyboard",
         "Play with the keyboard. It works next to a controller. The README lists the keys, and the F4 "
         "menu changes them, under hid.",
         {"hid.mnk_mode"},
         on_off,
         1},
        {"Mouse look", "The mouse turns the AC and its view.", {"acv.mouse_look"}, on_off, 1},
        {"Mouse speed",
         "How far the view turns when the mouse moves.",
         {"acv.mouse_speed"},
         {{"25%", "0.25"}, {"50%", "0.5"}, {"75%", "0.75"}, {"100%", "1"}, {"150%", "1.5"}, {"200%", "2"}, {"300%", "3"}},
         3},
        {"Mouse up and down", "Which way the view turns when the mouse moves up.", {"acv.mouse_invert_y"},
         {{"Normal", "false"}, {"Inverted", "true"}}, 0}}},
      {"Game",
       {{"Language",
         "The language of the game. The disc has these.",
         {"kernel.user_language"},
         languages,
         0}}},
  };
  return tabs;
}

rex::SettingBase* Find(const char* name) {
  auto setting = REX_SETTINGS().Find(name);
  return setting ? *setting : nullptr;
}

std::vector<std::string> Values(const Row& row, const Choice& choice) {
  std::istringstream in(choice.values);
  std::vector<std::string> values;
  for (std::string value; in >> value;) values.push_back(value);
  values.resize(row.settings.size(), values.back());
  return values;
}

bool Same(const std::string& a, const std::string& b) {
  char *a_end, *b_end;
  const double x = std::strtod(a.c_str(), &a_end), y = std::strtod(b.c_str(), &b_end);
  if (a_end != a.c_str() && b_end != b.c_str()) return x - y < 1e-6 && y - x < 1e-6;
  return a == b;
}

// The choice that the settings hold, or -1 when they hold another value.
int Current(const Row& row) {
  for (size_t i = 0; i < row.choices.size(); ++i) {
    const auto values = Values(row, row.choices[i]);
    bool all = true;
    for (size_t k = 0; k < values.size(); ++k) {
      const rex::SettingBase* setting = Find(row.settings[k]);
      all = all && setting && Same(setting->GetText(), values[k]);
    }
    if (all) return int(i);
  }
  return -1;
}

std::string CurrentLabel(const Row& row) {
  if (const int now = Current(row); now >= 0) return row.choices[size_t(now)].label;
  const rex::SettingBase* setting = Find(row.settings[0]);
  return setting ? setting->GetText() : "-";
}

bool IsLocked(const Row& row) {
  return std::ranges::any_of(row.settings, [](const char* name) {
    const rex::SettingBase* setting = Find(name);
    return !setting || setting->IsFrozen();
  });
}

bool IsPending(const Row& row) {
  return std::ranges::any_of(row.settings, [](const char* name) {
    const rex::SettingBase* setting = Find(name);
    return setting && setting->IsRestartPending();
  });
}

// Changes and saves a row. Returns the text of the error, empty when it worked.
std::string Choose(const Row& row, int index) {
  const auto values = Values(row, row.choices[size_t(index)]);
  for (size_t k = 0; k < values.size(); ++k) {
    if (auto set = REX_SETTINGS().SetText(row.settings[k], values[k]); !set) return set.error().GetDescription();
  }
  if (auto saved = rex::app::SaveSettings(); !saved) return "Not saved: " + saved.error().GetDescription();
  return {};
}

std::filesystem::path OtherProgram() {
  std::filesystem::path program = rex::platform::GetExecutableFolder() / kOtherGame.name;
#ifdef _WIN32
  program += ".exe";
#endif
  return program;
}

// Starts the program again, straight into the game. The settings that wait for this were saved,
// so an option of the command line must not override them again.
void Restart() {
  // An AppImage always starts with the program of ACV, so --no-launcher is not enough.
  const std::string at_once = std::string("--") + kGame.name;
  const std::span<const std::string> given = g_app->GetCommandLine().GetAll();
  const std::vector<std::string> pending = REX_SETTINGS().GetRestartPending();
  std::vector<std::string> args;
  for (size_t i = 0; i < given.size(); ++i) {
    const std::string& arg = given[i];
    const std::string name = arg.substr(0, arg.find('='));
    if (std::ranges::any_of(pending, [&](const std::string& setting) { return name == "--" + setting; })) {
      if (name == arg && i + 1 < given.size() && !given[i + 1].starts_with("--")) ++i;
    } else if (arg != "--no-launcher" && arg != at_once) {
      args.push_back(arg);
    }
  }
  args.push_back(at_once);
  rex::app::RequestRestart(args);
}

// ---------------------------------------------------------------------------------- Input

enum Nav { kUp, kDown, kLeft, kRight, kAccept, kBack, kTabBefore, kTabAfter, kNavCount };

struct Input {
  std::array<bool, kNavCount> pressed{};
  bool pad = false;  // The last input came from a controller, so the hints show its buttons.

  // One call for each frame.
  void Read() {
    static constexpr ImGuiKey kKeys[kNavCount] = {ImGuiKey_UpArrow, ImGuiKey_DownArrow, ImGuiKey_LeftArrow,
                                                  ImGuiKey_RightArrow, ImGuiKey_Enter, ImGuiKey_Escape,
                                                  ImGuiKey_Q, ImGuiKey_E};
    std::array<bool, kNavCount> down{};
    // The keyboard is also a controller, and one key must not count as both.
    const bool keys = g_app->GetInput().IsAnyKeyDown();
    for (rex::u32 user = 0; !keys && user < rex::hid::IInputSystem::kMaxUsers; ++user) {
      const auto reading = g_app->GetInput().GetState(user);
      if (!reading) continue;
      const auto& state = reading->state;
      const auto held = [&](int button) { return (state.buttons & button) != 0; };
      down[kUp] |= held(rex::hid::kPadDPadUp) || state.thumb_ly > 16000;
      down[kDown] |= held(rex::hid::kPadDPadDown) || state.thumb_ly < -16000;
      down[kLeft] |= held(rex::hid::kPadDPadLeft) || state.thumb_lx < -16000;
      down[kRight] |= held(rex::hid::kPadDPadRight) || state.thumb_lx > 16000;
      down[kAccept] |= held(rex::hid::kPadA);
      down[kBack] |= held(rex::hid::kPadB);
      down[kTabBefore] |= held(rex::hid::kPadLeftShoulder);
      down[kTabAfter] |= held(rex::hid::kPadRightShoulder);
    }
    const double now = ImGui::GetTime();
    for (int i = 0; i < kNavCount; ++i) {
      const bool repeats = i <= kRight;
      const bool key = ImGui::IsKeyPressed(kKeys[i], repeats);
      const bool button = down[i] && armed_ && (!down_[i] || (repeats && now >= next_[i]));
      if (button) next_[i] = now + (down_[i] ? 0.1 : 0.35);
      if (key || button) pad = button;
      pressed[i] = key || button;
    }
    if (ImGui::GetIO().MouseDelta.x != 0 || ImGui::GetIO().MouseDelta.y != 0) pad = false;
    // Buttons held since before the screen opened do nothing.
    armed_ = armed_ || std::ranges::none_of(down, [](bool d) { return d; });
    down_ = down;
  }

 private:
  std::array<bool, kNavCount> down_{};
  std::array<double, kNavCount> next_{};
  bool armed_ = false;
};

// ---------------------------------------------------------------------------------- Drawing

constexpr ImU32 kTeal = IM_COL32(70, 181, 152, 255), kTealDim = IM_COL32(104, 143, 133, 255);
constexpr ImU32 kLine = IM_COL32(43, 79, 72, 255), kLineBright = IM_COL32(73, 154, 133, 255);
constexpr ImU32 kText = IM_COL32(198, 212, 208, 255), kMute = IM_COL32(128, 146, 141, 255);
constexpr ImU32 kRed = IM_COL32(232, 106, 86, 255), kRedLine = IM_COL32(158, 60, 48, 255);
constexpr ImU32 kAmber = IM_COL32(217, 154, 74, 255), kOk = IM_COL32(82, 199, 157, 255);
constexpr ImU32 kSteel = IM_COL32(24, 29, 29, 232), kSteelLine = IM_COL32(38, 44, 44, 255);

struct Box {
  float x, y, w, h;
};

// A canvas in design units, 720 high.
struct Canvas {
  ImDrawList* list;
  ImVec2 origin;
  float scale;

  ImVec2 At(float x, float y) const { return {origin.x + x * scale, origin.y + y * scale}; }
  float Line() const { return std::max(1.0f, scale); }

  void Fill(Box b, ImU32 color) const { list->AddRectFilled(At(b.x, b.y), At(b.x + b.w, b.y + b.h), color); }
  void Fade(Box b, ImU32 left, ImU32 right) const {
    list->AddRectFilledMultiColor(At(b.x, b.y), At(b.x + b.w, b.y + b.h), left, right, right, left);
  }
  void Frame(Box b, ImU32 color) const {
    list->AddRect(At(b.x, b.y), At(b.x + b.w, b.y + b.h), color, 0, 0, Line());
  }
  // The L marks outside two or four corners of a frame.
  void Corners(Box b, ImU32 color, bool all) const {
    const auto mark = [&](float x, float y, float dx, float dy) {
      list->AddLine(At(x, y), At(x + dx, y), color, Line());
      list->AddLine(At(x, y), At(x, y + dy), color, Line());
    };
    mark(b.x - 4, b.y - 4, 8, 8);
    mark(b.x + b.w + 4, b.y + b.h + 4, -8, -8);
    if (all) {
      mark(b.x + b.w + 4, b.y - 4, -8, 8);
      mark(b.x - 4, b.y + b.h + 4, 8, -8);
    }
  }
  float Width(const std::string& text, float size) const {
    return g_font->CalcTextSizeA(size * scale, FLT_MAX, 0, text.c_str()).x / scale;
  }
  // Text in the middle of a line at y. align: 0 starts at x, 0.5 is centred on it, 1 ends there.
  void Text(float x, float y, float size, ImU32 color, const std::string& text, float align = 0) const {
    list->AddText(g_font, size * scale, At(x - Width(text, size) * align, y - size * 0.5f), color, text.c_str());
  }
  void Wrapped(Box b, float size, ImU32 color, const std::string& text) const {
    list->AddText(g_font, size * scale, At(b.x, b.y), color, text.c_str(), nullptr, b.w * scale);
  }
  void Panel(Box b) const {
    Fill(b, IM_COL32(15, 23, 22, 216));
    Frame(b, kLine);
    Corners(b, kLineBright, true);
  }
  void Square(float x, float y, ImU32 color) const { Fill({x, y - 3.5f, 7, 7}, color); }
  void Arrow(float x, float y, float dir, ImU32 color) const {
    list->AddTriangleFilled(At(x + 4 * dir, y), At(x - 4 * dir, y - 5), At(x - 4 * dir, y + 5), color);
  }

  bool Hovered(Box b) const {
    const ImVec2 mouse = ImGui::GetIO().MousePos, p = At(b.x, b.y), q = At(b.x + b.w, b.y + b.h);
    return mouse.x >= p.x && mouse.y >= p.y && mouse.x < q.x && mouse.y < q.y;
  }
  bool Clicked(Box b) const { return Hovered(b) && ImGui::IsMouseClicked(ImGuiMouseButton_Left); }

  // A button. True when it was clicked.
  bool Button(Box b, const char* text, bool red, bool selected) const {
    const bool lit = selected || Hovered(b);
    const ImU32 line = red ? (lit ? kRed : kRedLine) : (lit ? kTeal : kLine);
    Fill(b, red ? (lit ? IM_COL32(92, 28, 22, 220) : IM_COL32(24, 18, 18, 230))
                : (lit ? IM_COL32(28, 54, 48, 230) : IM_COL32(16, 26, 25, 230)));
    Frame(b, line);
    Corners(b, line, false);
    Text(b.x + b.w / 2, b.y + b.h / 2, 18, lit ? kText : red ? kRed : kTeal, text, 0.5f);
    return Clicked(b);
  }

  // The frame of a menu row. Returns the colour of its text.
  ImU32 RowFrame(Box b, bool selected) const {
    if (selected) {
      Fade(b, IM_COL32(26, 48, 43, 240), IM_COL32(19, 35, 32, 232));
      Corners(b, kTeal, false);
    } else {
      Fill(b, kSteel);
    }
    Frame(b, selected ? kLineBright : kSteelLine);
    Square(b.x + 16, b.y + b.h / 2, selected ? kTeal : IM_COL32(58, 74, 71, 255));
    return selected ? kTeal : kTealDim;
  }

  // Button hints that end at x. Returns the first one's left edge.
  float Hints(float x, float y, bool pad, std::initializer_list<std::array<const char*, 3>> hints) const {
    for (auto it = std::rbegin(hints); it != std::rend(hints); ++it) {
      const auto& [key, button, label] = *it;
      Text(x, y, 15, kMute, label, 1);
      x -= Width(label, 15) + 7;
      const std::string cap = pad ? button : key;
      const Box b{x - Width(cap, 13) - 14, y - 10, Width(cap, 13) + 14, 20};
      Fill(b, IM_COL32(18, 22, 22, 255));
      Frame(b, pad ? IM_COL32(61, 97, 90, 255) : IM_COL32(58, 69, 68, 255));
      Text(b.x + b.w / 2, y, 13, kText, cap, 0.5f);
      x = b.x - 16;
    }
    return x;
  }
};

// The settings list, shared by the launcher and the panel.
struct SettingsList {
  int tab = 0;
  int sel = 0;
  std::string error;

  const Tab& Active() const { return Tabs()[size_t(tab)]; }
  const Row* Selected() const {
    return sel < int(Active().rows.size()) ? &Active().rows[size_t(sel)] : nullptr;
  }

  void SetTab(int index) {
    tab = (index + int(Tabs().size())) % int(Tabs().size());
    sel = 0;
    error.clear();
  }

  void Step(int by) {
    const Row* row = Selected();
    if (!row) return;
    if (IsLocked(*row)) {
      error = "This can only be changed in the launcher, before the game starts.";
      return;
    }
    const int count = int(row->choices.size()), now = Current(*row);
    error = Choose(*row, now < 0 ? row->normal : (now + by + count) % count);
  }

  void Reset() {
    error.clear();
    for (const Row& row : Active().rows) {
      if (IsLocked(row) || Current(row) == row.normal) continue;
      if (std::string failed = Choose(row, row.normal); !failed.empty()) error = failed;
    }
  }

  // Draws the tabs and rows. extra is the number of buttons below them that up and down reach.
  void Update(const Canvas& c, const Input& in, Box area, float value_width, int extra) {
    if (in.pressed[kTabBefore]) SetTab(tab - 1);
    if (in.pressed[kTabAfter]) SetTab(tab + 1);
    float x = area.x;
    for (int i = 0; i < int(Tabs().size()); ++i) {
      const char* title = Tabs()[size_t(i)].title;
      const Box b{x, area.y, c.Width(title, 17) + 28, 30};
      const bool on = i == tab;
      c.Fill(b, on ? IM_COL32(145, 42, 32, 92) : IM_COL32(20, 25, 25, 255));
      c.Frame(b, on ? kRedLine : IM_COL32(40, 48, 47, 255));
      c.Text(b.x + b.w / 2, b.y + 15, 17, on ? kRed : kMute, title, 0.5f);
      if (c.Clicked(b)) SetTab(i);
      x += b.w + 6;
    }

    const int rows = int(Active().rows.size()), stops = rows + extra;
    if (in.pressed[kUp]) sel = (sel + stops - 1) % stops;
    if (in.pressed[kDown]) sel = (sel + 1) % stops;
    if (in.pressed[kUp] || in.pressed[kDown]) error.clear();
    if (in.pressed[kLeft]) Step(-1);
    if (in.pressed[kRight] || in.pressed[kAccept]) Step(+1);

    const ImVec2 moved = ImGui::GetIO().MouseDelta;
    for (int i = 0; i < rows; ++i) {
      const Box b{area.x, area.y + 42 + float(i) * 45, area.w, 40};
      const Box value{b.x + b.w - value_width, b.y, value_width, b.h};
      if (c.Hovered(b) && (moved.x != 0 || moved.y != 0) && sel != i) {
        sel = i;
        error.clear();
      }
      if (c.Clicked(b)) {
        sel = i;
        Step(c.Hovered({value.x, value.y, value.w / 2, value.h}) ? -1 : +1);
      }
      const Row& row = Active().rows[size_t(i)];
      const bool selected = i == sel, locked = IsLocked(row);
      const float y = b.y + b.h / 2;
      c.Text(b.x + 34, y, 18, c.RowFrame(b, selected), row.label);
      if (!locked) {
        c.Arrow(value.x + 6, y, -1, selected ? kRed : kRedLine);
        c.Arrow(value.x + value.w - 16, y, +1, selected ? kRed : kRedLine);
      }
      c.Text(value.x + value.w / 2 - 5, y, 17, locked ? kMute : IsPending(row) ? kAmber : kText, CurrentLabel(row),
             0.5f);
    }
  }
};

// A window without any ImGui look, which keeps the mouse from reaching what is behind it.
ImDrawList* BeginSurface(const char* name, ImVec2 size) {
  ImGui::SetNextWindowPos({0, 0});
  ImGui::SetNextWindowSize(size);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
  ImGui::Begin(name, nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                   ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoNav);
  ImGui::PopStyleVar();
  return ImGui::GetWindowDrawList();
}

// ---------------------------------------------------------------------------------- Launcher

class Launcher final : public rex::ui::DialogBase {
 public:
  std::optional<Decision> decision;

  bool Draw(ImGuiIO& io) override {
    // A close request can still draw a frame.
    ImDrawList* list = BeginSurface("##affogato", io.DisplaySize);
    list->AddRectFilled({0, 0}, io.DisplaySize, IM_COL32(3, 4, 4, 255));
    const float scale = std::min(io.DisplaySize.x / 1280, io.DisplaySize.y / 720);
    const Canvas c{list, {(io.DisplaySize.x - 1280 * scale) / 2, (io.DisplaySize.y - 720 * scale) / 2}, scale};
    input_.Read();
    Monitor(c);
    if (settings_open_) {
      Settings(c);
    } else {
      Title(c);
    }
    ImGui::End();
    return true;
  }

  bool WantsFile() const { return wants_file_; }

  // Asks for the disc image, or for the update when the disc is there, and copies the files out of it.
  // Not from Draw, as the dialog waits for the player.
  void ChooseFile(rex::ui::IUISystem& ui) {
    wants_file_ = false;
    const Files files;
    const bool disc = !files.has_game;
    rex::ui::FileDialogConfig config;
    config.title = std::string("Choose ") + (disc ? "the disc image" : game::kUpdate) + " of " + kGame.title;
    if (disc) config.filters = {{"Disc image", "iso"}, {"All files", "*"}};
    const auto chosen = ui.ShowFileDialog(config);
    if (!chosen) {
      error_ = "The file dialog did not open: " + chosen.error().GetDescription();
      return;
    }
    // Canceled. Zenity then gives an empty path.
    if (chosen->empty() || chosen->front().empty()) return;
    auto opened = REX_FILES()->OpenContainer(chosen->front());
    if (!opened || !Fits(**opened, disc)) {
      error_ = disc ? std::string("This is not an Xbox 360 disc image of ") + kGame.title + ", " + game::kDisc + "."
                    : std::string("This is not ") + game::kUpdate + " for this disc. If it is a zip, extract it first.";
      return;
    }
    error_.clear();
    copy_folder_ = disc ? files.game : files.update;
    // An unfinished copy must not look like a game.
    if (disc) copy_folder_ += ".part";
    copy_size_ = 0;
    for (const auto& node : (*opened)->GetNodes()) copy_size_ += node.info.size;
    copying_ = true;
    copier_ = std::jthread([this, files, disc, image = std::move(*opened)] {
      error_ = Copy(*image, copy_folder_, files, disc);
      copying_ = false;
    });
  }

 private:
  struct Files {
    std::filesystem::path game = g_app->GetTitleRuntime().GetTitlePaths().game_root.Get();
    std::filesystem::path update = g_app->GetTitleRuntime().GetTitlePaths().update_root.Get();
    bool has_game = Exists(game / "default.xex");
    bool has_update = Exists(game / "default.xexp") && Exists(update);
  };

  // Whether an image is the disc, or the update, that this program was made from.
  static bool Fits(const rex::filesystem::IContainerImage& image, bool disc) {
    const auto fits = [](const rex::kernel::XEXOptExecutionInfo* info) {
      return info && info->title_id == game::kTitleId && info->media_id == game::kMediaId;
    };
    if (!disc) {
      return image.GetHeader() && image.Find("default.xexp") && fits(&image.GetHeader()->metadata.execution_info);
    }
    const auto* program = image.Find("default.xex");
    if (!program) return false;
    std::vector<uint8_t> bytes(program->info.size);
    const auto read = image.Read(*program, 0, bytes);
    if (!read || *read != bytes.size()) return false;
    const auto xex = REX_FILES()->ParseXEX(bytes);
    using rex::kernel::XEXHeaderKey;
    return xex &&
           fits((*xex)->GetOptHeader<rex::kernel::XEXOptExecutionInfo>(XEXHeaderKey::kXEXHeaderExecutionInfo));
  }

  // Returns the text of the error, empty when it worked.
  static std::string Copy(const rex::filesystem::IContainerImage& image, const std::filesystem::path& folder,
                          const Files& files, bool disc) {
    std::error_code error;
    if (disc) std::filesystem::remove_all(folder, error);
    if (const auto extracted = image.Extract(folder); !extracted) return extracted.error().GetDescription();
    if (disc) {
      // This only removes an empty folder.
      if (std::filesystem::is_directory(files.game, error)) std::filesystem::remove(files.game, error);
      std::filesystem::rename(folder, files.game, error);
    } else {
      // The game reads this one next to default.xex.
      std::filesystem::copy_file(folder / "default.xexp", files.game / "default.xexp",
                                 std::filesystem::copy_options::overwrite_existing, error);
    }
    return error ? "Cannot write to " + files.game.string() + ": " + error.message() : std::string();
  }

  int CopiedPercent() const {
    uint64_t copied = 0;
    std::error_code error;
    for (std::filesystem::recursive_directory_iterator it(copy_folder_, error), end; !error && it != end;
         it.increment(error)) {
      std::error_code gone;
      if (it->is_regular_file(gone)) copied += it->file_size(gone);
    }
    return int(std::min<uint64_t>(copied * 100 / std::max<uint64_t>(copy_size_, 1), 99));
  }

  struct Item {
    const char* label;
    const char* help;
    enum { kStart, kOther, kSettings, kExit } action;
  };

  static bool Exists(const std::filesystem::path& path) {
    std::error_code error;
    return std::filesystem::exists(path, error);
  }

  static void Monitor(const Canvas& c) {
    c.list->AddRectFilledMultiColor(c.At(0, 0), c.At(1280, 720), IM_COL32(15, 17, 17, 255), IM_COL32(15, 17, 17, 255),
                                    IM_COL32(8, 9, 9, 255), IM_COL32(8, 9, 9, 255));
    c.list->PushClipRect(c.At(0, 0), c.At(1280, 720), true);
    for (const float x : {0.0f, 370.0f, 910.0f, 1280.0f}) {
      c.list->AddCircleFilled(c.At(x, 4), 22 * c.scale, IM_COL32(24, 26, 26, 255));
      c.list->AddCircle(c.At(x, 4), 22 * c.scale, IM_COL32(42, 45, 45, 255), 0, c.Line());
      c.list->AddCircleFilled(c.At(x, 4), 12 * c.scale, IM_COL32(40, 44, 44, 255));
    }
    c.list->PopClipRect();
    for (const float x : {10.0f, 1232.0f}) {
      for (const Box b : {Box{x, 114, 38, 170}, Box{x, 428, 38, 164}}) {
        c.Fill(b, IM_COL32(13, 15, 15, 255));
        c.Frame(b, IM_COL32(24, 27, 27, 255));
      }
    }
    for (const Box b : {Box{108, 46, 1064, 40}, Box{108, 648, 1064, 38}}) {
      c.Fill(b, IM_COL32(7, 8, 8, 255));
      c.Frame(b, IM_COL32(34, 38, 38, 255));
    }
    c.Fill({64, 98, 1152, 538}, IM_COL32(6, 9, 9, 255));
    c.Frame({64, 98, 1152, 538}, IM_COL32(28, 32, 32, 255));
    for (float y = 146; y < 636; y += 87) {
      for (float x = 128; x < 1216; x += 128) {
        c.Fill({x - 4, y, 9, 1}, IM_COL32(60, 82, 77, 130));
        c.Fill({x, y - 4, 1, 9}, IM_COL32(60, 82, 77, 130));
      }
    }
  }

  void Bars(const Canvas& c, const char* title, const std::string& band, bool bad) const {
    c.Text(128, 66, 23, kRed, title);
    c.Text(1152, 66, 17, kMute, "Affogato Launcher", 1);
    const float hints = settings_open_
                            ? c.Hints(1154, 667, input_.pad,
                                      {{"Q E", "LB RB", "Tab"}, {"ARROWS", "D-PAD", "Change"}, {"ESC", "B", "Back"}})
                            : c.Hints(1154, 667, input_.pad, {{"ENTER", "A", "Select"}, {"ESC", "B", "Exit"}});
    c.list->PushClipRect(c.At(108, 648), c.At(hints, 686), true);
    c.Text(126, 667, 17, bad ? kRed : kText, band);
    c.list->PopClipRect();
  }

  void Title(const Canvas& c) {
    const auto [game_folder, update_folder, has_game, has_update] = Files();
    const bool copying = copying_;
    const Row& resolution = Tabs()[0].rows[0];
    const Row& fullscreen = Tabs()[0].rows[1];

    const Box hero{289, 126, 702, 186};
    c.Panel(hero);
    c.Square(hero.x + 21, 153, kTeal);
    c.Text(hero.x + 38, 153, 22, kTeal, "Venide");
    c.Text(hero.x + 21, 190, 16, kMute, std::string(kGame.title) + " on PC,");
    c.Text(hero.x + 21, 211, 16, kMute, "recompiled from the");
    c.Text(hero.x + 21, 232, 16, kMute, "Xbox 360 version");
    Mark(c, hero.x + 275, 158, 1.22f);
    const struct {
      const char* name;
      std::string value;
      ImU32 color;
    } lines[] = {{"Game files", has_game ? "Found" : "Missing", has_game ? kOk : kRed},
                 {game::kUpdate, has_update ? "Found" : "Missing", has_update ? kOk : kRed},
                 {"Resolution", CurrentLabel(resolution), kText},
                 {"Screen", Current(fullscreen) == 1 ? "Fullscreen" : "Window", kText}};
    float y = 175;
    for (const auto& line : lines) {
      c.Text(hero.x + 459, y, 16, kMute, line.name);
      c.Text(hero.x + 681, y, 16, line.color, line.value, 1);
      y += 29;
    }

    // Each game has its own files, languages and settings, so the other one opens its own launcher.
    std::vector<Item> items = {
        {kGame.title, !has_game ? "Choose the disc image" : !has_update ? choose_update_.c_str() : "Start the game",
         Item::kStart}};
    if (has_other_) {
      items.insert(items.begin() + (1 - game::kIndex), {kOtherGame.title, "Change to this game", Item::kOther});
    }
    items.push_back({"Settings", "Resolution, sound, controls", Item::kSettings});
    items.push_back({"Exit", "", Item::kExit});
    const int count = int(items.size());
    if (input_.pressed[kUp]) sel_ = (sel_ + count - 1) % count;
    if (input_.pressed[kDown]) sel_ = (sel_ + 1) % count;
    bool accept = input_.pressed[kAccept];
    const ImVec2 moved = ImGui::GetIO().MouseDelta;
    for (int i = 0; i < count; ++i) {
      const Box b{373, 344 + float(i) * 54, 534, 48};
      if (c.Hovered(b) && (moved.x != 0 || moved.y != 0)) sel_ = i;
      if (c.Clicked(b)) {
        sel_ = i;
        accept = true;
      }
      c.Text(b.x + 34, b.y + 24, 20, c.RowFrame(b, i == sel_), items[size_t(i)].label);
      c.Text(b.x + b.w - 18, b.y + 24, 16, i == sel_ ? kText : kMute, items[size_t(i)].help, 1);
    }
    c.Text(112, 612, 15, kMute, "Requires your own copy of the game. No game files are included.");

    std::string band = "Ready.";
    if (copying) {
      band = "Copying the files: " + std::to_string(CopiedPercent()) + "%";
    } else if (!error_.empty()) {
      band = error_;
    } else if (!has_game) {
      band = std::string("Choose the .iso of your own Xbox 360 disc: ") + game::kDisc + ".";
    } else if (!has_update) {
      band = std::string("Choose ") + game::kUpdate + " for the disc. If it is in a zip, extract it first.";
    }
    Bars(c, "Venide", band, !copying && (!error_.empty() || !has_game || !has_update));
    if (copying) return;

    const auto action = items[size_t(sel_)].action;
    if (input_.pressed[kBack] || (accept && action == Item::kExit)) {
      decision = Decision::kExit;
    } else if (accept && action == Item::kSettings) {
      settings_open_ = true;
    } else if (accept && action == Item::kOther) {
      decision = Decision::kOtherGame;
    } else if (accept && has_game && has_update) {
      decision = Decision::kStart;
    } else if (accept) {
      wants_file_ = true;
    }
  }

  // The Venide mark, docs/brand/mark/venide-mark.svg.
  static void Mark(const Canvas& c, float x, float y, float size) {
    const auto shape = [&](std::initializer_list<ImVec2> points, ImU32 color) {
      std::vector<ImVec2> at;
      for (const ImVec2& p : points) at.push_back(c.At(x + p.x * size, y + p.y * size));
      c.list->AddConcavePolyFilled(at.data(), int(at.size()), color);
    };
    shape({{0, 0}, {22, 0}, {48, 68}, {74, 0}, {96, 0}, {58, 100}, {38, 100}}, IM_COL32(77, 125, 255, 255));
    shape({{48, -6}, {57, 28}, {48, 48}, {39, 28}}, IM_COL32(203, 189, 182, 255));
  }

  void Settings(const Canvas& c) {
    const Box main{120, 122, 700, 424}, info{840, 122, 320, 424};
    c.Panel(main);
    c.Panel(info);
    list_.Update(c, input_, {main.x + 18, main.y + 16, main.w - 36, 0}, 240, 2);
    const int rows = int(list_.Active().rows.size());
    const Row* row = list_.Selected();
    c.Square(info.x + 18, info.y + 30, kTeal);
    c.Text(info.x + 34, info.y + 30, 19, kTeal, row ? row->label : list_.Active().title);
    if (row) {
      c.Wrapped({info.x + 18, info.y + 54, info.w - 36, 0}, 17, kText, row->help);
      c.Text(info.x + 18, info.y + info.h - 26, 16, kMute, "Normal");
      c.Text(info.x + info.w - 18, info.y + info.h - 26, 16, kText, row->choices[size_t(row->normal)].label, 1);
    }
    const bool reset = c.Button({856, 572, 140, 38}, "Reset tab", false, list_.sel == rows);
    const bool finish = c.Button({1020, 572, 140, 38}, "Finish", true, list_.sel == rows + 1);
    if (reset || (input_.pressed[kAccept] && list_.sel == rows)) list_.Reset();
    Bars(c, "Settings", list_.error.empty() ? "Changes are saved at once." : list_.error, !list_.error.empty());
    if (finish || input_.pressed[kBack] || (input_.pressed[kAccept] && list_.sel == rows + 1)) {
      settings_open_ = false;
      list_ = {};
    }
  }

  Input input_;
  SettingsList list_;
  const bool has_other_ = Exists(OtherProgram());
  const std::string choose_update_ = std::string("Choose ") + game::kUpdate;
  int sel_ = has_other_ ? game::kIndex : 0;
  bool settings_open_ = false;
  bool wants_file_ = false;
  std::string error_;  // The thread writes it while copying_ is set.
  std::filesystem::path copy_folder_;
  uint64_t copy_size_ = 0;
  std::atomic<bool> copying_ = false;
  // shortcut: closing the window waits until the copy is done, copy file by file if that takes too long.
  std::jthread copier_;
};

// ---------------------------------------------------------------------------------- In-game panel

class Panel final : public rex::ui::DialogBase {
 public:
  bool Draw(ImGuiIO& io) override {
    g_panel_drawn = Clock::now();
    const float scale = std::min(io.DisplaySize.y / 720, io.DisplaySize.x / 560);
    const float height = io.DisplaySize.y / scale;
    const Canvas c{BeginSurface("##affogato_panel", {560 * scale, io.DisplaySize.y}), {0, 0}, scale};
    input_.Read();
    c.Fill({0, 0, 560, height}, IM_COL32(6, 9, 9, 236));
    c.Fill({559, 0, 1, height}, kLineBright);
    c.Text(24, 36, 23, kRed, "Settings");
    c.Text(536, 36, 16, kMute, "Venide", 1);

    const bool pending = !REX_SETTINGS().GetRestartPending().empty();
    list_.Update(c, input_, {24, 66, 512, 0}, 210, pending ? 3 : 2);
    const int rows = int(list_.Active().rows.size()), quit = rows + (pending ? 2 : 1);
    list_.sel = std::min(list_.sel, quit);

    const Box info{24, height - 232, 512, 116};
    c.Panel(info);
    std::string text = "Puts every setting of this tab back to normal.";
    if (!list_.error.empty()) {
      text = list_.error;
    } else if (const Row* row = list_.Selected()) {
      text = row->help;
    } else if (list_.sel == quit) {
      text = "Closes the game. Progress since the last save is lost.";
    } else if (list_.sel == rows + 1) {
      text = "Closes the game and starts it again. Progress since the last save is lost.";
    }
    c.Wrapped({info.x + 16, info.y + 14, info.w - 32, 0}, 17, list_.error.empty() ? kText : kRed, text);

    const float y = height - 94;
    const bool reset = c.Button({24, y, 112, 36}, "Reset tab", false, list_.sel == rows);
    if (reset || (input_.pressed[kAccept] && list_.sel == rows)) list_.Reset();
    if (pending) {
      const bool restart = c.Button({152, y, 256, 36}, "Restart now to apply changes", true, list_.sel == rows + 1);
      if (restart || (input_.pressed[kAccept] && list_.sel == rows + 1)) Restart();
    }
    if (c.Button({424, y, 112, 36}, "Quit game", true, list_.sel == quit) ||
        (input_.pressed[kAccept] && list_.sel == quit)) {
      rex::app::RequestShutdown(0);
    }
    c.Hints(536, height - 28, input_.pad,
            {{"Q E", "LB RB", "Tab"}, {"ARROWS", "D-PAD", "Change"}, {"ESC", "B", "Close"}});
    ImGui::End();
    return !input_.pressed[kBack];
  }

  void OnShow() override {
    input_ = {};
    list_ = {};
  }
  // The launcher has the same settings.
  bool OnToggle() override { return g_launcher_open; }
  // This frees the mouse, but also blocks the controller for the panel itself. Without the mouse
  // view the pad hooks in hooks.cpp keep the controller from the game instead.
  bool WantsExclusiveInput() const override {
    auto& input = g_app->GetInput().GetSettings();
    return input.mnk_mode.Get() && input.mnk_mouse.Get();
  }

 private:
  Input input_;
  SettingsList list_;
};

std::unique_ptr<rex::ui::IDialog> MakePanel(rex::ui::IUISystem&) { return std::make_unique<Panel>(); }

constexpr rex::ui::OverlayConfig kOverlays[] = {{"affogato", {rex::VirtualKey::kF9}, MakePanel}};

}  // namespace

rex::Result<void> Init(rex::app::TitleApp& app) {
  g_app = &app;
  ImFontConfig config;
  config.FontDataOwnedByAtlas = false;
  g_font = app.GetUI().GetFonts().AddFontFromMemoryTTF(const_cast<unsigned char*>(kFontData), sizeof kFontData, 0,
                                                       &config);
  return app.GetUI().AddOverlays(kOverlays);
}

std::optional<Decision> GetDecision(const rex::CLIArgList& args) {
  // This game first: with both options, the two programs must not start each other for ever.
  if (args.Has(kGame.name)) return Decision::kStart;
  if (args.Has(kOtherGame.name)) return Decision::kOtherGame;
  if (args.Has("no-launcher")) return Decision::kStart;
  return std::nullopt;
}

int RunOtherGame(const rex::CLIArgList& args) {
  const std::filesystem::path program = OtherProgram();
#ifdef _WIN32
  if (rex::platform::Relaunch(program, args.GetAll(), {})) return 0;
#else
  // The same process goes on, which Steam's game mode and the mount of an AppImage need.
  std::string path = program.string();
  std::vector<std::string> texts(args.GetAll().begin(), args.GetAll().end());
  std::vector<char*> argv = {path.data()};
  for (std::string& text : texts) argv.push_back(text.data());
  argv.push_back(nullptr);
  execv(path.c_str(), argv.data());
#endif
  std::fprintf(stderr, "%s cannot be started\n", program.string().c_str());
  return 1;
}

Decision RunLauncher(rex::app::TitleApp& app) {
  Launcher launcher;
  g_launcher_open = true;
  {
    const auto shown = app.GetUI().AddDialog(launcher);
    while (!launcher.decision && app.RunFrame()) {
      if (launcher.WantsFile()) launcher.ChooseFile(app.GetUI());
    }
  }
  g_launcher_open = false;
  const Decision decision = launcher.decision.value_or(Decision::kExit);
  if (decision != Decision::kStart || REX_SETTINGS().GetRestartPending().empty()) return decision;
  Restart();
  return Decision::kExit;
}

bool TakesPad(bool buttons_down) {
  // shortcut: one hold for all controllers, keep one for each if two can ever play on one PC.
  static std::atomic<bool> held = false;
  const bool open = Clock::now() - g_panel_drawn.load() < std::chrono::milliseconds(250);
  held = open || (held && buttons_down);
  return held;
}

}  // namespace affogato
