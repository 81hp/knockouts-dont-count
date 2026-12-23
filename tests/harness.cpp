// Offline test for knockouts-dont-count.asi: loads the real module with a fake
// VISE host whose "hook" hands the detour a fake game handler, then plays
// knockouts, kills and other events through it.
//
//   kdc_harness.exe <path to knockouts-dont-count.asi> <empty work dir> [mode]
//
// Modes: (none) the normal run; "off" = the ini says enabled = false; "busy" =
// VISE answers busy 3 times before the hook goes in; "busyforever" = never
// placed; "refused" = VISE refuses the hook (guard bytes differ: other build).
//
// Like the real VISE, the plugin's own call of the event native runs through
// the hooked handler, so a handed-back call passes the detour once more.

#include <vise.h>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

int g_failures = 0;
void check(bool ok, const std::string& what)
{
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok)
        ++g_failures;
}

struct Block {
    uint64_t* args;
    uint64_t* rets;
    int32_t status;
};
using Handler = void(void*);

constexpr uint32_t kJason = 0x257E5BACu;
constexpr uint32_t kLucia = 0x2FE5AF54u;
constexpr uint32_t kKnockout = 0x5ADDCB2Cu;
constexpr uint32_t kKill = 0x2EA3ED76u;
constexpr uint64_t kEventRva = 0x044FC1C0ull;
constexpr uint64_t kEventNative = 0x708516B9C4A33070ull;

// The fake game: every event that reaches the handler lowers the score by 1.
std::vector<uint32_t> g_applied; // events the game handler ran
float g_score = 10.0f;
void fake_game_handler(void* call)
{
    auto* b = static_cast<Block*>(call);
    if (!b || b->status < 0 || !b->args)
        return;
    g_applied.push_back(static_cast<uint32_t>(b->args[1]));
    g_score -= 1.0f;
}

struct HookRec {
    uint64_t rva;
    Handler* detour;
    std::vector<uint8_t> expected;
};
std::vector<HookRec> g_hooks;
vise_tick_fn g_tick = nullptr;
std::vector<std::string> g_host_log;
int g_busy_left = 0;
bool g_refuse = false;
int g_register_calls = 0;
// Target state per handle hi half: 0 alive, 1 dead, 2 dying, 3 gone, 4 no answer.
std::vector<std::pair<uint64_t, int>> g_targets;

int target_state(uint64_t hi)
{
    for (auto& [h, s] : g_targets)
        if (h == hi)
            return s;
    return 3;
}

void VISE_CALL host_log(void*, vise_log_level_t, vise_str_view_t m) { g_host_log.emplace_back(m.data, m.len); }
vise_status_t VISE_CALL host_register_tick(void*, vise_tick_fn fn, void*, vise_handle_t* out)
{
    g_tick = fn;
    *out = {1, 1};
    return VISE_OK;
}
vise_status_t VISE_CALL host_unregister_tick(void*, vise_handle_t) { g_tick = nullptr; return VISE_OK; }
vise_status_t VISE_CALL host_query(void*, vise_str_view_t name, int32_t* present)
{
    const std::string n(name.data, name.len);
    *present = (n == "hooks" || n == "natives") ? 1 : 0;
    return VISE_OK;
}
vise_status_t VISE_CALL host_register_hook(void*, const vise_hook_desc_v1* d, vise_handle_t* out)
{
    ++g_register_calls;
    if (g_busy_left > 0) {
        --g_busy_left;
        return VISE_ERR_UNAVAILABLE;
    }
    if (g_refuse)
        return VISE_ERR_NOT_FOUND;
    *d->original = reinterpret_cast<void*>(&fake_game_handler);
    g_hooks.push_back({d->target_rva, reinterpret_cast<Handler*>(d->detour),
                       std::vector<uint8_t>(d->expected, d->expected + d->expected_len)});
    *out = {static_cast<uint32_t>(g_hooks.size()), 1};
    return VISE_OK;
}
vise_status_t VISE_CALL host_unregister_hook(void*, vise_handle_t) { return VISE_OK; }

void game_calls_event(uint32_t key, uint32_t event, uint64_t lo, uint64_t hi, int32_t status = 0)
{
    uint64_t args[4] = {key, event, lo, hi};
    uint64_t rets[2] = {};
    Block b{args, rets, status};
    if (g_hooks.empty())
        fake_game_handler(&b);
    else
        g_hooks[0].detour(&b);
}

vise_status_t VISE_CALL host_invoke(void*, uint64_t hash, vise_native_ctx_v1* c)
{
    c->return_count = 1;
    c->returns[0] = 0;
    if (hash == kEventNative) {
        if (c->arg_count != 4)
            return VISE_ERR_INVALID_ARG;
        c->return_count = 0;
        game_calls_event(static_cast<uint32_t>(c->args[0]), static_cast<uint32_t>(c->args[1]), c->args[2], c->args[3]);
        return VISE_OK;
    }
    if (hash == 0xDBC5FD94E329B1B7ull) { // temperament value
        uint32_t bits = 0;
        std::memcpy(&bits, &g_score, 4);
        c->returns[0] = bits;
        return VISE_OK;
    }
    const int s = target_state(c->args[1]);
    if (s == 4)
        return VISE_ERR_UNAVAILABLE;
    if (hash == 0xD1F0E9882BD42914ull) // DOES_ENTITY_EXIST
        c->returns[0] = s != 3;
    else if (hash == 0x18AFB44582A4E077ull) // IS_ENTITY_DEAD
        c->returns[0] = s == 1;
    else if (hash == 0x7736AFC7CCE82124ull) // IS_PED_DEAD_OR_DYING (h, b)
        c->returns[0] = (c->arg_count == 3) && (s == 1 || s == 2);
    else
        return VISE_ERR_NOT_FOUND;
    return VISE_OK;
}

void tick(double seconds)
{
    for (double t = 0; t < seconds; t += 0.05)
        if (g_tick)
            g_tick(nullptr, 0.05);
}

std::string read_file(const fs::path& p)
{
    std::ifstream in(p, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

size_t count(const std::string& hay, const std::string& needle)
{
    size_t n = 0;
    for (size_t pos = hay.find(needle); pos != std::string::npos; pos = hay.find(needle, pos + 1))
        ++n;
    return n;
}

bool host_said(const std::string& s)
{
    for (auto& l : g_host_log)
        if (l.find(s) != std::string::npos)
            return true;
    return false;
}

int finish(void (*shutdown)(const vise_host_api_v1*), const vise_host_api_v1* host)
{
    shutdown(host);
    std::printf("%d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}

} // namespace

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0); // a crash must not swallow the lines before it
    if (argc < 3) {
        std::puts("usage: kdc_harness <asi> <workdir> [off|busy|busyforever|refused]");
        return 2;
    }
    const std::string mode = argc > 3 ? argv[3] : "";
    if (mode == "busy")
        g_busy_left = 3;
    if (mode == "busyforever")
        g_busy_left = 1 << 30;
    g_refuse = mode == "refused";

    const fs::path work = argv[2];
    fs::remove_all(work);
    const fs::path plugins = work / "bin" / "plugins";
    fs::create_directories(plugins);
    const fs::path asi = plugins / "knockouts-dont-count.asi";
    fs::copy_file(argv[1], asi);
    if (mode == "off")
        std::ofstream(plugins / "knockouts-dont-count.ini") << "[knockouts_dont_count]\r\nenabled = false\r\n";
    else if (mode.empty())
        std::ofstream(plugins / "knockouts-dont-count.ini") << "[knockouts_dont_count]\nenabled = true\n";

    HMODULE mod = LoadLibraryW(asi.c_str());
    check(mod != nullptr, "module loads");
    if (!mod)
        return 1;
    using Init = vise_status_t(VISE_CALL*)(const vise_host_api_v1*, vise_plugin_info_v1*);
    using Shutdown = void(VISE_CALL*)(const vise_host_api_v1*);
    auto init = reinterpret_cast<Init>(GetProcAddress(mod, "vise_plugin_init"));
    auto shutdown = reinterpret_cast<Shutdown>(GetProcAddress(mod, "vise_plugin_shutdown"));
    check(init && shutdown, "exports vise_plugin_init and vise_plugin_shutdown");

    vise_host_api_v1 host{};
    host.size = sizeof(host);
    host.abi_major = VISE_ABI_MAJOR;
    host.abi_minor = VISE_ABI_MINOR;
    host.log = &host_log;
    host.register_tick = &host_register_tick;
    host.unregister_tick = &host_unregister_tick;
    host.query_capability = &host_query;
    host.invoke_native = &host_invoke;
    host.register_hook = &host_register_hook;
    host.unregister_hook = &host_unregister_hook;
    vise_plugin_info_v1 info{};
    info.size = sizeof(info);
    check(init(&host, &info) == VISE_OK, "init returns ok");
    check(std::string(info.name.data, info.name.len) == "knockouts-dont-count" &&
              std::string(info.version.data, info.version.len) == "1.0.0" &&
              std::string(info.author.data, info.author.len) == "81hp_",
          "plugin info: knockouts-dont-count 1.0.0 by 81hp_");

    const fs::path logf = plugins / "knockouts-dont-count.log";
    if (mode == "off") {
        check(g_register_calls == 0 && g_tick == nullptr, "off: no hook requested, no tick");
        check(!fs::exists(logf), "off: no log file");
        check(host_said("knockouts-dont-count: off (enabled = false"), "off: vise.log says it is off");
        return finish(shutdown, &host);
    }
    if (mode == "refused") {
        check(g_register_calls == 1 && g_hooks.empty() && g_tick == nullptr, "refused: one try, tick removed");
        check(read_file(logf).find("WARN OFF: no hook on _ADD_STORY_CHARACTER_TEMPERAMENT_EVENT: the game code "
                                   "differs (not build 1.0.2.1)") != std::string::npos,
              "refused: the log says why");
        return finish(shutdown, &host);
    }
    if (mode == "busyforever") {
        tick(200.0);
        check(g_hooks.empty() && g_register_calls <= 12,
              "busy forever: nothing placed, tries stay few (" + std::to_string(g_register_calls) + ")");
        check(read_file(logf).find("WARN OFF this session: the hook was still busy after 180 s") != std::string::npos,
              "busy forever: give-up line");
        check(host_said("knockouts-dont-count: OFF this session"), "busy forever: give-up line in vise.log");
        return finish(shutdown, &host);
    }
    if (mode == "busy") {
        check(g_register_calls == 1 && g_hooks.empty(), "busy: one try at start");
        tick(30.0);
        check(g_register_calls == 4 && g_hooks.size() == 1, "busy: placed on the 4th try");
        check(read_file(logf).find("ON (hook placed after 3 busy tries)") != std::string::npos, "busy: ON line");
    }

    check(g_hooks.size() == 1 && g_hooks[0].rva == kEventRva && g_hooks[0].expected.size() == 30 &&
              g_hooks[0].expected[0] == 0x56 && g_hooks[0].expected[29] == 0xfb,
          "exactly one hook: the temperament event handler with its 30 guard bytes");
    check(g_tick != nullptr, "tick registered");

    const uint64_t lo = 0x16A53233E1BCE964ull;
    g_targets = {{0xA1, 0}, {0xB2, 1}, {0xC3, 2}, {0xD4, 4}};

    // 1. Knockout, target alive: held, then dropped.
    g_applied.clear();
    game_calls_event(kJason, kKnockout, lo, 0xA1);
    check(g_applied.empty(), "knockout: not passed to the game at once");
    tick(0.1);
    check(g_applied.empty(), "knockout, target alive: dropped (score unchanged)");
    game_calls_event(kLucia, kKnockout, lo, 0xA1);
    tick(0.1);
    check(g_applied.empty(), "Lucia's knockout dropped too");

    // 2. Knockout, target dead/dying/gone/unclear at the tick: handed back once each.
    for (const uint64_t hi : {0xB2ull, 0xC3ull, 0xE5ull, 0xD4ull}) {
        g_applied.clear();
        game_calls_event(kJason, kKnockout, lo, hi);
        tick(0.1);
        check(g_applied.size() == 1 && g_applied[0] == kKnockout,
              "knockout with target state " + std::to_string(target_state(hi)) + ": handed to the game once");
    }

    // 3. Everything else reaches the game at once.
    g_applied.clear();
    game_calls_event(kJason, kKill, lo, 0xA1);
    game_calls_event(0x12345678u, kKnockout, lo, 0xA1); // not Jason or Lucia
    game_calls_event(kJason, kKnockout, 0, 0);          // no target
    game_calls_event(kJason, kKnockout, lo, 0xA1, -1);  // error status
    check(g_applied.size() == 3, "kill, other character and no-target calls reach the game at once (" +
                                     std::to_string(g_applied.size()) + "; the error-status call is the game's own)");
    tick(0.1);
    check(g_applied.size() == 3, "nothing extra after the tick");
    {
        g_applied.clear();
        g_hooks[0].detour(nullptr);
        check(g_applied.empty(), "null call block: passed to the handler as is");
    }

    // 4. Flood: 40 knockouts in one frame, 32 held, the rest go through.
    g_applied.clear();
    for (int i = 0; i < 40; ++i)
        game_calls_event(kJason, kKnockout, lo, 0xA1);
    check(g_applied.size() == 8, "flood: 8 over the 32-call limit reach the game (" + std::to_string(g_applied.size()) + ")");
    tick(0.1);
    check(g_applied.size() == 8, "flood: the 32 held ones are dropped");

    const std::string text = read_file(logf);
    check(text.find("==== knockouts-dont-count 1.0.0 start ====") != std::string::npos, "start line");
    check(text.find("BLOCKED a knockout for Jason (target alive); Criminal Profile stays at 10.00") != std::string::npos,
          "the first block line shows the unchanged score");
    check(count(text, "BLOCKED a knockout for Jason (target alive); Criminal Profile stays at ") == 33,
          "a BLOCKED line per dropped knockout (" +
              std::to_string(count(text, "BLOCKED a knockout for Jason")) + ")");
    check(count(text, "BLOCKED a knockout for Lucia") == 1, "Lucia's block line");
    check(count(text, "passed a knockout for Jason to the game") == 4, "a line per handed-back knockout");
    check(text.find("robbery") == std::string::npos, "no robbery-only wording");
    check(host_said("knockouts-dont-count: BLOCKED a knockout"), "block lines in vise.log");

    shutdown(&host);
    check(read_file(logf).find("session end (34 knockout(s) blocked)") != std::string::npos, "session end line");
    g_applied.clear();
    game_calls_event(kJason, kKnockout, lo, 0xA1);
    check(g_applied.size() == 1, "after shutdown a late detour call only passes through");
    std::printf("%d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
