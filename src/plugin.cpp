// Knockouts Don't Count: a VISE plugin that blocks the story Criminal Profile
// ("temperament" in the game's natives) penalty for knocking someone
// unconscious (store clerks and people in the street) as Jason or Lucia, GTA VI
// build 1.0.2.1 only. Tested in game with weapon knockouts; fist and stealth
// knockouts are not confirmed yet.
//
// How it works: the hook on PLAYER::_ADD_STORY_CHARACTER_TEMPERAMENT_EVENT
// holds back only calls with the knockout event 0x5ADDCB2C (rules.hpp) for
// Jason or Lucia with a target. On the next game tick the target is checked:
// alive and not dying -> the call is dropped (BLOCKED). Dead, dying, gone or
// unclear -> the call is handed to the game unchanged, so a knockout that ends
// in a death still counts. Hits that don't knock the target out, wounds,
// kills and car hits send other events and are never held. Dropping is safe for the caller: in 1.0.2.1 the
// handler writes no return value. The plugin never writes the score itself.
//
// Safety on other game builds: the hook carries the handler's first 30 bytes,
// so on any other build VISE refuses it and nothing is changed.
//
// Settings: knockouts-dont-count.ini next to this .asi (enabled = false turns
// it off). Log: knockouts-dont-count.log next to this .asi, same lines in vise.log.

#include "rules.hpp"

#include <vise.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <share.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <span>
#include <string>

namespace {

constexpr const char *kName = "knockouts-dont-count";
constexpr const char *kVersion = "1.0.0";
constexpr const char *kAuthor = "81hp_";

// PLAYER::_ADD_STORY_CHARACTER_TEMPERAMENT_EVENT's handler in 1.0.2.1 and its
// first whole instructions (30 bytes), the guard VISE checks before it hooks.
constexpr uint64_t kEventRva = 0x044FC1C0ull;
constexpr std::array<uint8_t, 30> kEventStart = {
    0x56, 0x57, 0x48, 0x83, 0xec, 0x38, 0x83, 0x79, 0x10, 0x00, 0x48, 0x89, 0xce, 0x78, 0x39,
    0x48, 0x8d, 0x3d, 0x0a, 0x83, 0x5d, 0x06, 0x48, 0x89, 0xf9, 0xe8, 0x62, 0x89, 0xb0, 0xfb};
constexpr uint32_t kEventSlots = 4; // key, event, target handle (2 slots)

constexpr uint64_t kEventNative = 0x708516B9C4A33070ull; // (i32 key, u32 event, handle)
constexpr uint64_t kGetValue = 0xDBC5FD94E329B1B7ull;    // _GET_STORY_CHARACTER_TEMPERAMENT_VALUE (i32 key) -> f32
constexpr uint64_t kDoesEntityExist = 0xD1F0E9882BD42914ull;
constexpr uint64_t kIsEntityDead = 0x18AFB44582A4E077ull;
constexpr uint64_t kIsPedDeadOrDying = 0x7736AFC7CCE82124ull; // (h, b)

constexpr size_t kMaxLogBytes = 1024 * 1024;

// The handler's argument block: [+0] the 8-byte argument slots, [+8] the
// return slots, [+10h] a status the handler checks (negative = error path).
struct NativeCallBlock {
    uint64_t *args;
    uint64_t *rets;
    int32_t status;
};

using NativeHandler = void(void *call);

// ---------------------------------------------------------------------------
// Detour -> tick hand-off. The detour runs on the game thread that calls the
// native and outside VISE's fault guard: it only copies the arguments and, for
// a knockout, holds the call back for the tick. No natives, no logging.
// ---------------------------------------------------------------------------

struct Held {
    uint64_t slots[kEventSlots];
    uint64_t ms; // GetTickCount64 when the call was made
    SYSTEMTIME wall;
};

constexpr size_t kHeldSize = 32;

struct Queue {
    std::mutex mutex;
    std::array<Held, kHeldSize> held{};
    size_t count = 0;
};

// Live for the whole process: a detour may still be running after shutdown.
Queue g_queue;
NativeHandler *g_original = nullptr;
std::atomic<bool> g_block_enabled{false}; // only while the hook is in and the tick runs
std::atomic<bool> g_replaying{false};     // the tick is handing a held call back to the game
thread_local bool t_replaying = false;

// SEH needs a function without C++ unwinding; a bad pointer just means "not ours".
bool copy_slots(const void *call, uint64_t *out) noexcept
{
    __try {
        const auto *block = static_cast<const NativeCallBlock *>(call);
        if (block->status < 0 || block->args == nullptr)
            return false;
        for (uint32_t i = 0; i < kEventSlots; ++i)
            out[i] = block->args[i];
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// True when the call was taken in (the caller must then skip the original).
bool hold_back(void *call) noexcept
{
    if (call == nullptr || !g_block_enabled.load(std::memory_order_relaxed) || t_replaying ||
        g_replaying.load(std::memory_order_acquire))
        return false;
    Held h{};
    if (!copy_slots(call, h.slots) ||
        !kdc::is_block_candidate(true, static_cast<uint32_t>(h.slots[0]), static_cast<uint32_t>(h.slots[1]),
                                 h.slots[2], h.slots[3]))
        return false;
    h.ms = GetTickCount64();
    GetLocalTime(&h.wall);
    std::lock_guard<std::mutex> lock(g_queue.mutex);
    if (g_queue.count >= kHeldSize)
        return false; // full: let it through rather than lose it
    g_queue.held[g_queue.count++] = h;
    return true;
}

void detour(void *call)
{
    if (hold_back(call))
        return; // the handler writes no return value; the tick decides
    g_original(call);
}

// ---------------------------------------------------------------------------
// Tick-side state (script tick thread only)
// ---------------------------------------------------------------------------

enum class HookState : uint8_t { Waiting, Placed, Refused };

struct ModState {
    vise::Host host{nullptr};
    vise_handle_t tick{};
    vise_handle_t hook{};
    HookState hook_state = HookState::Waiting;
    FILE *file = nullptr;
    double clock = 0.0;
    bool retrying = false;
    double retry_at = kdc::kRetryFirstS;
    double retry_wait = kdc::kRetryFirstS;
    uint32_t busy_tries = 0;
    uint64_t blocked = 0;
};

ModState g_mod;

const char *key_name(uint32_t key)
{
    return key == kdc::kKeyJason ? "Jason" : (key == kdc::kKeyLucia ? "Lucia" : "?");
}

// One line to the plugin's log and to vise.log. Flushed at once: the game is
// often closed with Alt+F4.
void note(vise_log_level_t level, const std::string &text, const SYSTEMTIME *when = nullptr)
{
    g_mod.host.log(level, std::string(kName) + ": " + text);
    if (!g_mod.file)
        return;
    SYSTEMTIME t{};
    if (when)
        t = *when;
    else
        GetLocalTime(&t);
    std::fprintf(g_mod.file, "%04u-%02u-%02u %02u:%02u:%02u %s%s\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
                 t.wSecond, level >= VISE_LOG_WARN ? "WARN " : "", text.c_str());
    std::fflush(g_mod.file);
}

void info(const std::string &text) { note(VISE_LOG_INFO, text); }
void warn(const std::string &text) { note(VISE_LOG_WARN, text); }

// Returns -1 when the native did not answer.
// extra_bool >= 0 pushes one more bool argument (IS_PED_DEAD_OR_DYING is (Ped, BOOL) in 1.0.2.1).
int ask_entity(uint64_t hash, vise::NativeHandle h, int extra_bool = -1)
{
    vise::NativeCall c{};
    c.push_handle(h);
    if (extra_bool >= 0)
        c.push_bool(extra_bool != 0);
    if (g_mod.host.invoke_native(hash, c) != VISE_OK || c.ctx.return_count < 1u)
        return -1;
    return c.return_i32() != 0 ? 1 : 0;
}

std::string score_text(uint32_t key)
{
    vise::NativeCall v{};
    v.push_i32(static_cast<int32_t>(key));
    if (g_mod.host.invoke_native(kGetValue, v) != VISE_OK || v.ctx.return_count < 1u)
        return "?";
    const float value = v.return_f32();
    if (!std::isfinite(value))
        return "?";
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2f", static_cast<double>(value));
    return buf;
}

// A held-back knockout: drop it, or give it to the game unchanged.
void decide_held(const Held &r)
{
    const auto key = static_cast<uint32_t>(r.slots[0]);
    const auto event = static_cast<uint32_t>(r.slots[1]);
    const vise::NativeHandle h{r.slots[2], r.slots[3]};
    const int exists = ask_entity(kDoesEntityExist, h);
    const int dead = exists == 1 ? ask_entity(kIsEntityDead, h) : -1;
    const int dying = exists == 1 ? ask_entity(kIsPedDeadOrDying, h, 1) : -1;
    // Script ticks can stall for seconds. A late call is decided the same way
    // (a target that died meanwhile is passed on), only marked in the log.
    const uint64_t age_ms = GetTickCount64() - r.ms;
    std::string late;
    if (age_ms > kdc::kLateMs)
        late = " (decided late, after " + std::to_string(age_ms) + " ms)";

    if (kdc::should_block(exists, dead, dying)) {
        ++g_mod.blocked;
        note(VISE_LOG_INFO,
             std::string("BLOCKED a knockout for ") + key_name(key) + " (target alive); Criminal Profile stays at " +
                 score_text(key) + late,
             &r.wall);
        return;
    }

    vise::NativeCall c{};
    c.push_i32(static_cast<int32_t>(key));
    c.push_u32(event);
    c.push_handle(h);
    t_replaying = true;
    g_replaying.store(true, std::memory_order_release);
    const vise_status_t st = g_mod.host.invoke_native(kEventNative, c);
    g_replaying.store(false, std::memory_order_release);
    t_replaying = false;
    char buf[160];
    std::snprintf(buf, sizeof(buf), "%s a knockout for %s to the game (target exists=%d dead=%d dying=%d)%s",
                  st == VISE_OK ? "passed" : "COULD NOT pass", key_name(key), exists, dead, dying, late.c_str());
    note(st == VISE_OK ? VISE_LOG_INFO : VISE_LOG_WARN, buf, &r.wall);
}

// ---------------------------------------------------------------------------
// Hook placement with retry (VISE answers "busy" while it cannot pause the
// game's threads, which happens while the game is still starting them).
// ---------------------------------------------------------------------------

const char *why(vise_status_t status)
{
    switch (status) {
    case VISE_ERR_NOT_FOUND:
        return "the game code differs (not build 1.0.2.1)";
    case VISE_ERR_NOT_SUPPORTED:
        return "VISE cannot hook it (see vise.log)";
    case VISE_ERR_ALREADY_REGISTERED:
        return "another plugin hooks it already";
    case VISE_ERR_UNAVAILABLE:
        return "busy right now";
    default:
        return "failed (see vise.log)";
    }
}

// One try. Returns true when VISE answered busy (try again later).
bool try_hook()
{
    const auto st = g_mod.host.register_hook(kEventRva, &detour, &g_original, &g_mod.hook,
                                             std::span<const uint8_t>(kEventStart));
    if (st == VISE_OK) {
        g_mod.hook_state = HookState::Placed;
        g_block_enabled.store(true, std::memory_order_relaxed);
        info(g_mod.busy_tries ? "ON (hook placed after " + std::to_string(g_mod.busy_tries) +
                                    " busy tries): knockouts do not lower the Criminal Profile"
                              : std::string("ON: knockouts do not lower the Criminal Profile"));
        return false;
    }
    if (st == VISE_ERR_UNAVAILABLE) {
        ++g_mod.busy_tries;
        return true;
    }
    g_mod.hook_state = HookState::Refused;
    warn(std::string("OFF: no hook on _ADD_STORY_CHARACTER_TEMPERAMENT_EVENT: ") + why(st));
    return false;
}

void retry_hook()
{
    if (!g_mod.retrying || g_mod.clock < g_mod.retry_at)
        return;
    if (!try_hook()) {
        g_mod.retrying = false;
        return;
    }
    if (g_mod.clock >= kdc::kRetryForS) {
        g_mod.retrying = false;
        warn("OFF this session: the hook was still busy after " + std::to_string(static_cast<int>(kdc::kRetryForS)) +
             " s (" + std::to_string(g_mod.busy_tries) + " tries). Restart the game to turn it on.");
        return;
    }
    g_mod.retry_at = g_mod.clock + g_mod.retry_wait;
    g_mod.retry_wait = kdc::next_retry_wait(g_mod.retry_wait);
}

void VISE_CALL on_tick(void *, double dt)
{
    if (!std::isfinite(dt) || dt < 0.0)
        dt = 0.0;
    g_mod.clock += dt;
    try {
        retry_hook();
        static std::array<Held, kHeldSize> held; // tick thread only; kept off the stack
        size_t n = 0;
        {
            std::lock_guard<std::mutex> lock(g_queue.mutex);
            n = g_queue.count;
            for (size_t i = 0; i < n; ++i)
                held[i] = g_queue.held[i];
            g_queue.count = 0;
        }
        for (size_t i = 0; i < n; ++i)
            decide_held(held[i]);
    } catch (...) {
    }
}

// ---------------------------------------------------------------------------
// Files next to the plugin
// ---------------------------------------------------------------------------

std::wstring plugin_dir()
{
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&plugin_dir), &self))
        return {};
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetModuleFileNameW(self, path.data(), static_cast<DWORD>(path.size()));
        if (len == 0)
            return {};
        if (len < path.size()) {
            path.resize(len);
            break;
        }
        path.resize(path.size() * 2);
    }
    const auto slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos)
        return {};
    return path.substr(0, slash + 1);
}

// Missing or unreadable file = on.
bool read_enabled(const std::wstring &dir)
{
    FILE *f = _wfsopen((dir + L"knockouts-dont-count.ini").c_str(), L"rb", _SH_DENYNO);
    if (!f)
        return true;
    std::string text;
    char buf[1024];
    size_t got = 0;
    while (text.size() < 64 * 1024 && (got = std::fread(buf, 1, sizeof(buf), f)) > 0)
        text.append(buf, got);
    std::fclose(f);
    return kdc::ini_switch(text, "enabled", true);
}

void open_log(const std::wstring &dir)
{
    const std::wstring path = dir + L"knockouts-dont-count.log";
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a) &&
        (a.nFileSizeHigh != 0 || a.nFileSizeLow > kMaxLogBytes))
        MoveFileExW(path.c_str(), (path + L".old").c_str(), MOVEFILE_REPLACE_EXISTING);
    // Shared for reading, so the log can be opened while the game runs.
    g_mod.file = _wfsopen(path.c_str(), L"ab", _SH_DENYWR);
}

// A hot reload runs init again in the same module: start from a clean slate.
void reset_session()
{
    g_block_enabled.store(false, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(g_queue.mutex);
        g_queue.count = 0;
    }
    g_mod.tick = {};
    g_mod.hook = {};
    g_mod.hook_state = HookState::Waiting;
    g_mod.clock = 0.0;
    g_mod.retrying = false;
    g_mod.retry_at = kdc::kRetryFirstS;
    g_mod.retry_wait = kdc::kRetryFirstS;
    g_mod.busy_tries = 0;
    g_mod.blocked = 0;
}

} // namespace

VISE_PLUGIN_ENTRY(const vise_host_api_v1 *host, vise_plugin_info_v1 *plugin_info)
{
    const vise::Host api(host);
    if (const auto status = api.check(); status != VISE_OK)
        return status;
    if (g_mod.host)
        return VISE_ERR_ALREADY_REGISTERED;
    if (const auto status = vise::fill_info(plugin_info, kName, kVersion, kAuthor); status != VISE_OK)
        return status;
    g_mod.host = api;
    reset_session();

    const std::wstring dir = plugin_dir();
    if (!dir.empty()) {
        if (!read_enabled(dir)) {
            api.log(VISE_LOG_INFO, "knockouts-dont-count: off (enabled = false in knockouts-dont-count.ini)");
            return VISE_OK;
        }
        open_log(dir);
    }
    info(std::string("==== ") + kName + " " + kVersion + " start ====");
    if (!api.has_hooks() || !api.has_natives()) {
        warn("OFF: this VISE has no function hooks or natives");
        return VISE_OK;
    }

    // The tick first: without it nothing could decide a held call, so the hook
    // is only placed when the tick is there.
    if (api.register_tick(&on_tick, nullptr, &g_mod.tick) != VISE_OK) {
        g_mod.tick = {};
        warn("OFF: VISE gave no game tick");
        return VISE_OK;
    }
    if (try_hook()) {
        g_mod.retrying = true;
        info("waiting: VISE is busy right now; the hook is tried again for up to " +
             std::to_string(static_cast<int>(kdc::kRetryForS)) + " s");
    } else if (g_mod.hook_state == HookState::Refused) {
        (void)api.unregister_tick(g_mod.tick); // nothing left to do this session
        g_mod.tick = {};
    }
    return VISE_OK;
}

VISE_PLUGIN_SHUTDOWN(const vise_host_api_v1 *host)
{
    if (g_mod.host.get() != host)
        return;
    // VISE removed the hook before this; a detour still finishing only touches
    // g_queue, g_original and the atomics, which live for the whole process.
    // Calls still held at this point end with the session.
    g_block_enabled.store(false, std::memory_order_relaxed);
    if (g_mod.tick.id != 0)
        (void)g_mod.host.unregister_tick(g_mod.tick);
    info("session end (" + std::to_string(g_mod.blocked) + " knockout(s) blocked)");
    if (g_mod.file) {
        std::fclose(g_mod.file);
        g_mod.file = nullptr;
    }
    g_mod.tick = {};
    g_mod.hook = {};
    g_mod.host = vise::Host(nullptr);
}
