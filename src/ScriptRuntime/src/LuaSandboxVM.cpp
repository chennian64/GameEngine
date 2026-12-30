#include "ScriptRuntime/LuaSandboxVM.hpp"
#include "CoreBase/Logger.hpp"
#include "CoreBase/Math.hpp"

extern "C" {
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
}

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace wce {

namespace {

constexpr int32_t kAiHandlerInstrBudget = 20000; // VM ops per call (hook granularity: 1000)
constexpr int32_t kAiHandlerMaxFaults = 3;       // consecutive faults before a handler is disabled

EntityHandle ArgUnit(lua_State* L, int idx) {
    return EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, idx)));
}

static_assert(LUA_EXTRASPACE >= sizeof(LuaSandboxVM*), "LUA_EXTRASPACE must hold LuaSandboxVM*");

inline LuaSandboxVM* GetVM(lua_State* L) noexcept {
    return *static_cast<LuaSandboxVM**>(lua_getextraspace(L));
}

// A unit group is a plain Lua array stored in the per-VM __WCE_UNIT_GROUPS table.
// This keeps group actions usable from ECA without adding new ISimHost surface.
void PushUnitGroupsTable(lua_State* L) {
    lua_getglobal(L, "__WCE_UNIT_GROUPS");
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setglobal(L, "__WCE_UNIT_GROUPS");
    }
}

void PushUnitGroup(lua_State* L, const char* name) {
    PushUnitGroupsTable(L);
    lua_getfield(L, -1, name);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setfield(L, -3, name);
    }
    lua_remove(L, -2);
}

void ResetUnitGroup(lua_State* L, const char* name) {
    PushUnitGroupsTable(L);
    lua_newtable(L);
    lua_setfield(L, -2, name);
    lua_pop(L, 1);
}

bool UnitGroupContains(lua_State* L, int groupIndex, lua_Integer unit) {
    const lua_Integer n = static_cast<lua_Integer>(luaL_len(L, groupIndex));
    for (lua_Integer i = 1; i <= n; ++i) {
        lua_rawgeti(L, groupIndex, i);
        const bool hit = lua_isinteger(L, -1) && lua_tointeger(L, -1) == unit;
        lua_pop(L, 1);
        if (hit) return true;
    }
    return false;
}

std::string NormalizeSourceName(const char* raw) {
    if (!raw) return {};
    std::string s(raw);
    if (!s.empty() && (s[0] == '@' || s[0] == '=')) s.erase(s.begin());
    return s;
}

std::string DescribeLuaValue(lua_State* L, int idx) {
    int t = lua_type(L, idx);
    switch (t) {
        case LUA_TNIL: return "nil";
        case LUA_TBOOLEAN: return lua_toboolean(L, idx) ? "true" : "false";
        case LUA_TNUMBER: {
            if (lua_isinteger(L, idx)) return std::to_string(lua_tointeger(L, idx));
            std::ostringstream oss;
            oss << lua_tonumber(L, idx);
            return oss.str();
        }
        case LUA_TSTRING: return std::string("\"") + lua_tostring(L, idx) + "\"";
        case LUA_TTABLE: return "{table len=" + std::to_string(lua_rawlen(L, idx)) + "}";
        case LUA_TFUNCTION: return "<function>";
        case LUA_TTHREAD: return "<coroutine>";
        default: return lua_typename(L, t);
    }
}

std::string LuaErrorText(lua_State* L, int idx) {
    const char* s = lua_tostring(L, idx);
    return s ? std::string(s) : DescribeLuaValue(L, idx);
}

struct TopLevelGuard {
    int32_t instrCount = 0;
    int32_t limit = 200000;
};

void TopLevelCountHook(lua_State* L, lua_Debug*) {
    auto* vm = GetVM(L);
    if (vm) vm->onHook(L, LUA_HOOKCOUNT, 0);
}

} // namespace

LuaSandboxVM::LuaSandboxVM() = default;

LuaSandboxVM::~LuaSandboxVM() {
    shutdown();
}

void* LuaSandboxVM::SandboxAlloc(void* ud, void* ptr, std::size_t osize, std::size_t nsize) {
    auto* vm = static_cast<LuaSandboxVM*>(ud);
    std::size_t oldBytes = ptr ? osize : 0;
    if (nsize == 0) {
        if (ptr) {
            vm->memUsedBytes_ = (vm->memUsedBytes_ >= oldBytes) ? (vm->memUsedBytes_ - oldBytes) : 0;
            std::free(ptr);
        }
        return nullptr;
    }
    std::size_t projected = (vm->memUsedBytes_ >= oldBytes) ? (vm->memUsedBytes_ - oldBytes + nsize) : nsize;
    if (projected > vm->config_.maxMemoryBytes) {
        return nullptr; // Hard memory quota enforced safely!
    }
    void* next = std::realloc(ptr, nsize);
    if (next) {
        vm->memUsedBytes_ = projected;
    }
    return next;
}

void LuaSandboxVM::LuaDebugHook(lua_State* L, lua_Debug* ar) {
    auto* vm = GetVM(L);
    if (!vm || !ar) return;
    vm->onHook(L, ar->event, ar->currentline);
}

bool LuaSandboxVM::initialize(ISimHost* host, const SandboxConfig& cfg) {
    shutdown();
    host_ = host;
    config_ = cfg;
    memUsedBytes_ = 0;

    L_ = lua_newstate(&LuaSandboxVM::SandboxAlloc, this);
    if (!L_) return false;

    // Store VM pointer in Lua 5.4 extraspace (inherited automatically by lua_newthread) -> O(1) deref.
    *static_cast<LuaSandboxVM**>(lua_getextraspace(L_)) = this;
    // Enable Lua 5.4 generational GC for low-pause short-lived event/AI objects.
    lua_gc(L_, LUA_GCGEN, 0, 0);

    // Open ONLY safe standard libraries (NO io, NO os, NO package, NO debug, NO coroutine!)
    // coroutine.create/wrap would spawn threads the quota hook cannot track.
    const luaL_Reg safeLibs[] = {
        {LUA_GNAME, luaopen_base},
        {LUA_TABLIBNAME, luaopen_table},
        {LUA_STRLIBNAME, luaopen_string},
        {LUA_UTF8LIBNAME, luaopen_utf8},
        {LUA_MATHLIBNAME, luaopen_math},
        {nullptr, nullptr}
    };
    for (const luaL_Reg* lib = safeLibs; lib->func != nullptr; ++lib) {
        luaL_requiref(L_, lib->name, lib->func, 1);
        lua_pop(L_, 1);
    }

    // Strip unsafe filesystem/loader globals from base (load/loadstring can compile arbitrary chunks
    // at runtime, bypassing the transpiler SourceMap and syntax checks)
    const char* stripped[] = {"dofile", "loadfile", "load", "loadstring", "io", "os", "package", "debug", "require", "coroutine"};
    for (const char* name : stripped) {
        lua_pushnil(L_);
        lua_setglobal(L_, name);
    }
    // string.dump exposes raw bytecode; strip it from the string library
    lua_getglobal(L_, "string");
    if (lua_istable(L_, -1)) {
        lua_pushnil(L_);
        lua_setfield(L_, -2, "dump");
    }
    lua_pop(L_, 1);

    registerEngineBindings();
    return true;
}

void LuaSandboxVM::shutdown() {
    coroutines_.clear();
    threadToSeq_.clear();
    while (!wakeQueue_.empty()) wakeQueue_.pop();
    readyQueue_.clear();
    aiThread_ = nullptr;
    aiThreadRef_ = LUA_NOREF;
    aiThreadBusy_ = false;
    activeTopInstr_ = nullptr;
    listeners_.clear();
    periodics_.clear();
    aiHandlerCount_ = 0;
    aiFaults_.clear();
    debugState_ = DebugRunState::Running;
    pauseInfo_.reset();
    pausedSeqId_ = 0;
    stepMode_ = DebugStepMode::None;
    stepOwnerSeq_ = 0;
    pauseNextLine_ = false;
    lastPausedSeqId_ = 0;
    lastPausedFile_.clear();
    lastPausedLine_ = -1;
    breakpoints_.clear();
    enabledBreakpointCount_ = 0;
    errors_.clear();
    sourceMap_.clear();

    if (L_) {
        lua_close(L_);
        L_ = nullptr;
    }
    memUsedBytes_ = 0;
}

bool LuaSandboxVM::CompileToBytecode(std::string_view source, std::string_view chunkName,
                                     std::vector<uint8_t>& outBytecode, std::string* outError) {
    lua_State* tmp = luaL_newstate();
    if (!tmp) return false;
    std::string taggedName = "@" + std::string(chunkName);
    int status = luaL_loadbuffer(tmp, source.data(), source.size(), taggedName.c_str());
    if (status != LUA_OK) {
        if (outError) *outError = LuaErrorText(tmp, -1);
        lua_close(tmp);
        return false;
    }
    outBytecode.clear();
    auto writer = [](lua_State*, const void* p, std::size_t sz, void* ud) -> int {
        auto* vec = static_cast<std::vector<uint8_t>*>(ud);
        const auto* bytes = static_cast<const uint8_t*>(p);
        vec->insert(vec->end(), bytes, bytes + sz);
        return 0;
    };
    int dumpRes = lua_dump(tmp, writer, &outBytecode, 0); // strip=0 keeps debug line info!
    lua_close(tmp);
    return dumpRes == 0;
}

bool LuaSandboxVM::CheckSyntax(std::string_view source, std::string_view chunkName,
                               int32_t* outErrorLine, std::string* outError) {
    if (outErrorLine) *outErrorLine = -1;
    if (outError) outError->clear();
    lua_State* tmp = luaL_newstate();
    if (!tmp) return false;
    std::string taggedName = "@" + std::string(chunkName);
    int status = luaL_loadbuffer(tmp, source.data(), source.size(), taggedName.c_str());
    if (status != LUA_OK) {
        std::string msg = lua_tostring(tmp, -1) ? lua_tostring(tmp, -1) : "syntax error";
        if (outError) *outError = msg;
        if (outErrorLine) {
            auto c1 = msg.find(':');
            if (c1 != std::string::npos) {
                auto c2 = msg.find(':', c1 + 1);
                if (c2 != std::string::npos && c2 > c1 + 1) {
                    try { *outErrorLine = std::stoi(msg.substr(c1 + 1, c2 - c1 - 1)); } catch (...) {}
                }
            }
        }
        lua_close(tmp);
        return false;
    }
    lua_close(tmp);
    return true;
}

bool LuaSandboxVM::executeScript(std::string_view source, std::string_view chunkName, std::string* outError) {
    if (!L_) return false;
    std::string taggedName = "@" + std::string(chunkName);
    int status = luaL_loadbuffer(L_, source.data(), source.size(), taggedName.c_str());
    if (status != LUA_OK) {
        std::string err = LuaErrorText(L_, -1);
        lua_pop(L_, 1);
        recordError(L_, err);
        if (outError) *outError = err;
        return false;
    }
    // Re-running a chunk (hot reload) must not stack duplicate listeners/timers.
    purgeChunkRegistrations(std::string(chunkName));
    activeChunk_ = std::string(chunkName);
    bool ok = runTopLevelChunk(outError);
    activeChunk_.clear();
    return ok;
}

bool LuaSandboxVM::runTopLevelChunk(std::string* outError) {
    // The loaded chunk function sits on top of L_'s stack. Run it on a dedicated coroutine so
    // the instruction-quota hook can yield out (a hook yield cannot be caught by pcall, while a
    // luaL_error raised from a hook can).
    lua_State* co = lua_newthread(L_); // [chunk, thread]
    lua_insert(L_, -2);                // [thread, chunk]
    lua_xmove(L_, co, 1);              // [thread], co: [chunk]

    int32_t topInstr = 0;
    int32_t* prevTopInstr = activeTopInstr_;
    activeTopInstr_ = &topInstr;
    lua_sethook(co, &LuaSandboxVM::LuaDebugHook, LUA_MASKCOUNT, 1000);

    int nres = 0;
    int status = lua_resume(co, L_, 0, &nres);

    bool ok = true;
    std::string err;
    if (status == LUA_YIELD) {
        err = "Script instruction quota exceeded (" + std::to_string(config_.maxInstructionsPerResume) + " ops)";
        ok = false;
    } else if (status != LUA_OK) {
        // On error, nres counts the error object itself: read it before popping results.
        err = LuaErrorText(co, -1);
        ok = false;
    } else if (nres > 0) {
        lua_pop(co, nres);
    }

    lua_sethook(co, nullptr, 0, 0);
    activeTopInstr_ = prevTopInstr;

    lua_pop(L_, 1); // pop the thread
    if (!ok) {
        recordError(co, err);
        if (outError) *outError = err;
    }
    return ok;
}

bool LuaSandboxVM::executeBytecode(std::span<const uint8_t> bytecode, std::string_view chunkName, std::string* outError) {
    if (!L_) return false;
    std::string taggedName = "@" + std::string(chunkName);
    int status = luaL_loadbufferx(L_, reinterpret_cast<const char*>(bytecode.data()), bytecode.size(), taggedName.c_str(), "b");
    if (status != LUA_OK) {
        std::string err = LuaErrorText(L_, -1);
        lua_pop(L_, 1);
        recordError(L_, err);
        if (outError) *outError = err;
        return false;
    }
    purgeChunkRegistrations(std::string(chunkName));
    activeChunk_ = std::string(chunkName);
    bool ok = runTopLevelChunk(outError);
    activeChunk_.clear();
    return ok;
}

void LuaSandboxVM::purgeChunkRegistrations(const std::string& chunk) {
    if (!L_ || chunk.empty()) return;
    for (auto lit = listeners_.begin(); lit != listeners_.end();) {
        auto& entries = lit->second;
        entries.erase(std::remove_if(entries.begin(), entries.end(),
                                     [&](const ListenerEntry& e) {
                                         if (e.chunk != chunk) return false;
                                         if (e.funcRef != LUA_NOREF) luaL_unref(L_, LUA_REGISTRYINDEX, e.funcRef);
                                         return true;
                                     }),
                      entries.end());
        if (entries.empty()) lit = listeners_.erase(lit);
        else ++lit;
    }
    periodics_.erase(std::remove_if(periodics_.begin(), periodics_.end(),
                                    [&](const PeriodicRegistration& p) {
                                        if (p.chunk != chunk) return false;
                                        if (p.luaFuncRef != LUA_NOREF) luaL_unref(L_, LUA_REGISTRYINDEX, p.luaFuncRef);
                                        return true;
                                    }),
                     periodics_.end());
    recountAIHandlers();
}

// ---- Engine C++20 -> Lua Bindings ----
void LuaSandboxVM::registerEngineBindings() {
    lua_newtable(L_);

    auto bindFn = [&](const char* name, lua_CFunction fn) {
        lua_pushcfunction(L_, fn);
        lua_setfield(L_, -2, name);
    };

    // Event Registration
    bindFn("RegisterEvent", [](lua_State* L) -> int {
        const char* ev = luaL_checkstring(L, 1);
        luaL_checktype(L, 2, LUA_TFUNCTION);
        return GetVM(L)->onRegisterEvent(L, ev, "");
    });
    bindFn("RegisterRegionEvent", [](lua_State* L) -> int {
        const char* ev = luaL_checkstring(L, 1);
        // Copy before lua_replace(): the string loses its stack anchor and can be collected
        // while onRegisterEvent() grows the registry table.
        std::string regId(luaL_checkstring(L, 2));
        luaL_checktype(L, 3, LUA_TFUNCTION);
        lua_pushvalue(L, 3);
        lua_replace(L, 2);
        return GetVM(L)->onRegisterEvent(L, ev, regId);
    });
    bindFn("RegisterAbilityEvent", [](lua_State* L) -> int {
        const char* abId = luaL_checkstring(L, 1);
        luaL_checktype(L, 2, LUA_TFUNCTION);
        return GetVM(L)->onRegisterEvent(L, "OnAbilityCast", abId);
    });
    bindFn("RegisterPeriodic", [](lua_State* L) -> int {
        return GetVM(L)->onRegisterPeriodic(L);
    });

    // Coroutine Wait (yields cleanly without blocking!)
    bindFn("Wait", [](lua_State* L) -> int {
        return GetVM(L)->onLuaWait(L);
    });

    // Per-coroutine EventContext Getters (safe across nested events & Wait!)
    bindFn("GetTriggeringUnit", [](lua_State* L) -> int {
        const auto* ctx = GetVM(L)->currentContextFor(L);
        lua_pushinteger(L, ctx ? static_cast<lua_Integer>(ctx->triggeringUnit.pack()) : 0);
        return 1;
    });
    bindFn("GetAttackingUnit", [](lua_State* L) -> int {
        const auto* ctx = GetVM(L)->currentContextFor(L);
        lua_pushinteger(L, ctx ? static_cast<lua_Integer>(ctx->attackingUnit.pack()) : 0);
        return 1;
    });
    bindFn("GetTargetUnit", [](lua_State* L) -> int {
        const auto* ctx = GetVM(L)->currentContextFor(L);
        lua_pushinteger(L, ctx ? static_cast<lua_Integer>(ctx->targetUnit.pack()) : 0);
        return 1;
    });
    bindFn("GetDamageAmount", [](lua_State* L) -> int {
        const auto* ctx = GetVM(L)->currentContextFor(L);
        lua_pushnumber(L, ctx ? static_cast<lua_Number>(ctx->damageAmount) : 0.0);
        return 1;
    });
    bindFn("GetEnteredRegion", [](lua_State* L) -> int {
        const auto* ctx = GetVM(L)->currentContextFor(L);
        lua_pushstring(L, ctx ? ctx->regionId.c_str() : "");
        return 1;
    });
    bindFn("GetEventText", [](lua_State* L) -> int {
        const auto* ctx = GetVM(L)->currentContextFor(L);
        lua_pushstring(L, ctx ? ctx->eventText.c_str() : "");
        return 1;
    });
    bindFn("GetUiEventTag", [](lua_State* L) -> int {
        const auto* ctx = GetVM(L)->currentContextFor(L);
        lua_pushstring(L, ctx ? ctx->uiEventTag.c_str() : "");
        return 1;
    });
    bindFn("GetTriggeringPlayer", [](lua_State* L) -> int {
        const auto* ctx = GetVM(L)->currentContextFor(L);
        lua_pushinteger(L, ctx ? ctx->triggeringPlayer : 0);
        return 1;
    });
    bindFn("GetCastTargetX", [](lua_State* L) -> int {
        const auto* ctx = GetVM(L)->currentContextFor(L);
        lua_pushnumber(L, ctx ? static_cast<lua_Number>(ctx->targetX) : 0.0);
        return 1;
    });
    bindFn("GetCastTargetY", [](lua_State* L) -> int {
        const auto* ctx = GetVM(L)->currentContextFor(L);
        lua_pushnumber(L, ctx ? static_cast<lua_Number>(ctx->targetY) : 0.0);
        return 1;
    });

    // Unit Lifecycle & Queries (Generational EntityHandle packed as 64-bit integer)
    bindFn("CreateUnit", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        int32_t owner = static_cast<int32_t>(luaL_checkinteger(L, 1));
        const char* proto = luaL_checkstring(L, 2);
        float x = static_cast<float>(luaL_checknumber(L, 3));
        float y = static_cast<float>(luaL_checknumber(L, 4));
        EntityHandle h = host ? host->createUnit(owner, proto, x, y) : kInvalidEntity;
        lua_pushinteger(L, static_cast<lua_Integer>(h.pack()));
        return 1;
    });
    bindFn("IsUnitAlive", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        lua_pushboolean(L, host && host->isUnitAlive(h));
        return 1;
    });
    bindFn("KillUnit", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        if (host) host->killUnit(h);
        return 0;
    });
    bindFn("RemoveUnit", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        if (host) host->removeUnit(h);
        return 0;
    });
    bindFn("GetUnitX", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        float x = 0.0f, y = 0.0f;
        if (host) host->getUnitPos(h, x, y);
        lua_pushnumber(L, x);
        return 1;
    });
    bindFn("GetUnitY", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        float x = 0.0f, y = 0.0f;
        if (host) host->getUnitPos(h, x, y);
        lua_pushnumber(L, y);
        return 1;
    });
    bindFn("GetUnitHP", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        lua_pushnumber(L, host ? host->getUnitHP(h) : 0.0);
        return 1;
    });
    bindFn("GetUnitMaxHP", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        lua_pushnumber(L, host ? host->getUnitMaxHP(h) : 0.0);
        return 1;
    });
    bindFn("SetUnitHP", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        float hp = static_cast<float>(luaL_checknumber(L, 2));
        if (host) host->setUnitHP(h, hp);
        return 0;
    });
    bindFn("GetUnitOwner", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        lua_pushinteger(L, host ? host->getUnitOwner(h) : 0);
        return 1;
    });
    bindFn("GetUnitProtoId", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        std::string pid = host ? host->getUnitProtoId(h) : "";
        lua_pushstring(L, pid.c_str());
        return 1;
    });

    // Movement & Orders
    bindFn("OrderMoveTo", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        float x = static_cast<float>(luaL_checknumber(L, 2));
        float y = static_cast<float>(luaL_checknumber(L, 3));
        if (host) host->orderMoveTo(h, x, y);
        return 0;
    });
    bindFn("OrderAttackMoveTo", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        float x = static_cast<float>(luaL_checknumber(L, 2));
        float y = static_cast<float>(luaL_checknumber(L, 3));
        if (host) host->orderAttackMoveTo(h, x, y);
        return 0;
    });
    // RTS order details: stop / face / owner / attack-target / two-point patrol
    bindFn("StopUnit", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        if (host) host->orderStop(h);
        return 0;
    });
    bindFn("SetUnitFacing", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        // Author-facing angle is degrees (0 = +Y, clockwise); simulate in radians.
        float degrees = static_cast<float>(luaL_checknumber(L, 2));
        constexpr float kDeg2Rad = 3.14159265358979323846f / 180.0f;
        if (host) host->setUnitFacing(h, degrees * kDeg2Rad);
        return 0;
    });
    bindFn("SetUnitOwner", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        int32_t owner = static_cast<int32_t>(luaL_checkinteger(L, 2));
        if (host) host->setUnitOwner(h, owner);
        return 0;
    });
    bindFn("HoldUnit", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        bool hold = lua_isnoneornil(L, 2) ? true : (lua_toboolean(L, 2) != 0);
        if (host) host->setUnitHold(h, hold);
        return 0;
    });
    bindFn("OrderAttackUnit", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        auto target = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 2)));
        if (host) host->orderAttackUnit(h, target);
        return 0;
    });
    bindFn("PatrolUnit", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        float x1 = static_cast<float>(luaL_checknumber(L, 2));
        float y1 = static_cast<float>(luaL_checknumber(L, 3));
        float x2 = static_cast<float>(luaL_checknumber(L, 4));
        float y2 = static_cast<float>(luaL_checknumber(L, 5));
        if (host) host->orderPatrol(h, x1, y1, x2, y2);
        return 0;
    });

    // Scripted camera, HUD message and dynamic regions
    bindFn("CameraFocus", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        float x = static_cast<float>(luaL_checknumber(L, 1));
        float y = static_cast<float>(luaL_checknumber(L, 2));
        float distance = static_cast<float>(luaL_optnumber(L, 3, 22.0));
        float yawDeg = static_cast<float>(luaL_optnumber(L, 4, 0.0));
        float pitchDeg = static_cast<float>(luaL_optnumber(L, 5, 48.0));
        float duration = static_cast<float>(luaL_optnumber(L, 6, 0.6));
        if (host) host->cameraFocus(x, y, distance, yawDeg, pitchDeg, duration);
        return 0;
    });
    bindFn("CameraFocusUnit", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        float distance = static_cast<float>(luaL_optnumber(L, 2, 18.0));
        float duration = static_cast<float>(luaL_optnumber(L, 3, 0.6));
        float x = 0.0f, y = 0.0f;
        if (host && host->getUnitPos(h, x, y)) host->cameraFocus(x, y, distance, 0.0f, 48.0f, duration);
        return 0;
    });
    bindFn("CameraReset", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        float duration = static_cast<float>(luaL_optnumber(L, 1, 0.6));
        if (host) host->cameraReset(duration);
        return 0;
    });
    bindFn("PlayCameraPreset", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        const char* presetId = luaL_checkstring(L, 1);
        if (host) host->playCameraPreset(presetId);
        return 0;
    });
    bindFn("CampaignAdvance", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        if (host) host->campaignAdvance();
        return 0;
    });
    bindFn("DeclareVictory", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        const char* reason = luaL_optstring(L, 1, "");
        if (host) host->declareVictory(reason);
        return 0;
    });
    bindFn("DeclareDefeat", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        const char* reason = luaL_optstring(L, 1, "");
        if (host) host->declareDefeat(reason);
        return 0;
    });
    bindFn("SetCampaignVariable", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        const char* key = luaL_checkstring(L, 1);
        const char* value = luaL_checkstring(L, 2);
        if (host) host->setCampaignVariable(key, value);
        return 0;
    });
    bindFn("GetCampaignVariable", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        const char* key = luaL_checkstring(L, 1);
        const std::string value = host ? host->campaignVariable(key) : std::string{};
        lua_pushlstring(L, value.data(), value.size());
        return 1;
    });
    bindFn("IsBlightedAt", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        const float x = static_cast<float>(luaL_checknumber(L, 1));
        const float y = static_cast<float>(luaL_checknumber(L, 2));
        lua_pushboolean(L, host && host->terrainBlightAt(x, y) ? 1 : 0);
        return 1;
    });
    bindFn("ShowHudMessage", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        const char* text = luaL_checkstring(L, 1);
        float duration = static_cast<float>(luaL_optnumber(L, 2, 3.0));
        if (host) host->showHudMessage(text, duration);
        return 0;
    });
    bindFn("SetLeaderboard", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        const char* title = luaL_checkstring(L, 1);
        const char* rows = luaL_checkstring(L, 2);
        if (host) host->setLeaderboard(title, rows);
        return 0;
    });
    bindFn("HideLeaderboard", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        if (host) host->hideLeaderboard();
        return 0;
    });
    bindFn("AddRegion", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        const char* id = luaL_checkstring(L, 1);
        const char* name = id;
        int idx = 2;
        if (lua_gettop(L) >= 6 || lua_type(L, 2) == LUA_TSTRING) {
            name = luaL_optstring(L, 2, id);
            idx = 3;
        }
        float minX = static_cast<float>(luaL_checknumber(L, idx));
        float minY = static_cast<float>(luaL_checknumber(L, idx + 1));
        float maxX = static_cast<float>(luaL_checknumber(L, idx + 2));
        float maxY = static_cast<float>(luaL_checknumber(L, idx + 3));
        if (host) host->addRegion(id, name, minX, minY, maxX, maxY);
        return 0;
    });
    bindFn("RemoveRegion", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        const char* id = luaL_checkstring(L, 1);
        if (host) host->removeRegion(id);
        return 0;
    });
    bindFn("CloseDialogue", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        if (host) host->closeDialogue();
        return 0;
    });
    // Trigger cross-calls: generated code registers functions into __WCE_TRIGGERS / __WCE_TRIGGER_ENABLED.
    bindFn("RunTrigger", [](lua_State* L) -> int {
        const char* triggerId = luaL_checkstring(L, 1);
        lua_getglobal(L, "__WCE_TRIGGERS");
        if (!lua_istable(L, -1)) {
            lua_pop(L, 1);
            return 0;
        }
        lua_getfield(L, -1, triggerId);
        if (!lua_isfunction(L, -1)) {
            lua_pop(L, 2);
            return 0;
        }
        int ref = luaL_ref(L, LUA_REGISTRYINDEX); // pops function, table remains
        lua_pop(L, 1);
        auto* vm = GetVM(L);
        EventContext ctx;
        if (const EventContext* cur = vm->currentContextFor(L)) ctx = *cur;
        // Recursion depth = parent coroutine depth + 1, so A -> B -> A cannot loop forever.
        int32_t depth = 0;
        if (auto it = vm->threadToSeq_.find(L); it != vm->threadToSeq_.end()) {
            if (auto cit = vm->coroutines_.find(it->second); cit != vm->coroutines_.end()) {
                depth = cit->second.depth + 1;
            }
        }
        vm->spawnCoroutine(ref, ctx, depth);
        // spawnCoroutine has already moved the function into the new thread; drop the temporary registry ref.
        luaL_unref(L, LUA_REGISTRYINDEX, ref);
        return 0;
    });
    bindFn("EnableTrigger", [](lua_State* L) -> int {
        const char* triggerId = luaL_checkstring(L, 1);
        bool enabled = lua_isnoneornil(L, 2) ? true : (lua_toboolean(L, 2) != 0);
        lua_getglobal(L, "__WCE_TRIGGER_ENABLED");
        if (!lua_istable(L, -1)) {
            lua_newtable(L);
            lua_pushvalue(L, -1);
            lua_setglobal(L, "__WCE_TRIGGER_ENABLED");
        }
        lua_pushboolean(L, enabled ? 1 : 0);
        lua_setfield(L, -2, triggerId);
        lua_pop(L, 1);
        return 0;
    });
    // Explicit disable: an action that forgot the `enabled=false` arg must not flip to "enable".
    bindFn("DisableTrigger", [](lua_State* L) -> int {
        const char* triggerId = luaL_checkstring(L, 1);
        lua_getglobal(L, "__WCE_TRIGGER_ENABLED");
        if (!lua_istable(L, -1)) {
            lua_newtable(L);
            lua_pushvalue(L, -1);
            lua_setglobal(L, "__WCE_TRIGGER_ENABLED");
        }
        lua_pushboolean(L, 0);
        lua_setfield(L, -2, triggerId);
        lua_pop(L, 1);
        return 0;
    });
    bindFn("IsTriggerEnabled", [](lua_State* L) -> int {
        const char* triggerId = luaL_checkstring(L, 1);
        lua_getglobal(L, "__WCE_TRIGGER_ENABLED");
        bool enabled = true;
        if (lua_istable(L, -1)) {
            lua_getfield(L, -1, triggerId);
            enabled = lua_isnil(L, -1) ? true : (lua_toboolean(L, -1) != 0);
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
        lua_pushboolean(L, enabled ? 1 : 0);
        return 1;
    });

    // Combat, Buffs & Abilities
    bindFn("DealDamage", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto src = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        auto dst = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 2)));
        float amt = static_cast<float>(luaL_checknumber(L, 3));
        if (host) host->dealDamage(src, dst, amt);
        return 0;
    });
    bindFn("AddBuff", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto dst = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        const char* buffId = luaL_checkstring(L, 2);
        float dur = lua_gettop(L) >= 3 ? static_cast<float>(luaL_checknumber(L, 3)) : -1.0f;
        if (host) host->addBuff(dst, buffId, dur);
        return 0;
    });
    bindFn("RemoveBuff", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto dst = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        const char* buffId = luaL_checkstring(L, 2);
        if (host) host->removeBuff(dst, buffId);
        return 0;
    });
    bindFn("CastAbilityAtPoint", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto caster = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        const char* abId = luaL_checkstring(L, 2);
        float x = static_cast<float>(luaL_checknumber(L, 3));
        float y = static_cast<float>(luaL_checknumber(L, 4));
        int32_t lvl = lua_gettop(L) >= 5 ? static_cast<int32_t>(luaL_checkinteger(L, 5)) : 1;
        if (host) host->castAbilityAtPoint(caster, abId, x, y, lvl);
        return 0;
    });

    // RPG Systems: Mana, Exp, Items, Ability Book, Talents, Collisions
    bindFn("GetUnitMana", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        lua_pushnumber(L, host ? host->getUnitMana(h) : 0.0);
        return 1;
    });
    bindFn("GetUnitMaxMana", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        lua_pushnumber(L, host ? host->getUnitMaxMana(h) : 0.0);
        return 1;
    });
    bindFn("SetUnitMana", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        float mp = static_cast<float>(luaL_checknumber(L, 2));
        if (host) host->setUnitMana(h, mp);
        return 0;
    });
    bindFn("AddHeroExp", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        int32_t exp = static_cast<int32_t>(luaL_checkinteger(L, 2));
        if (host) host->addHeroExp(h, exp);
        return 0;
    });
    bindFn("GetHeroLevel", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        lua_pushinteger(L, host ? host->getHeroLevel(h) : 1);
        return 1;
    });
    bindFn("GiveItem", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        const char* itemId = luaL_checkstring(L, 2);
        lua_pushboolean(L, host && host->giveItem(h, itemId));
        return 1;
    });
    bindFn("UseItem", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        int32_t slot = static_cast<int32_t>(luaL_checkinteger(L, 2));
        lua_pushboolean(L, host && host->useItemSlot(h, slot));
        return 1;
    });
    bindFn("DropItem", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        int32_t slot = static_cast<int32_t>(luaL_checkinteger(L, 2));
        lua_pushboolean(L, host && host->dropItemSlot(h, slot));
        return 1;
    });
    bindFn("HasItem", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        const char* itemId = luaL_checkstring(L, 2);
        lua_pushboolean(L, host && host->hasItem(h, itemId));
        return 1;
    });
    bindFn("SpawnGroundItem", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        const char* itemId = luaL_checkstring(L, 1);
        float x = static_cast<float>(luaL_checknumber(L, 2));
        float y = static_cast<float>(luaL_checknumber(L, 3));
        if (host) host->spawnGroundItem(itemId, x, y);
        return 0;
    });
    bindFn("UpgradeAbility", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        const char* abId = luaL_checkstring(L, 2);
        lua_pushboolean(L, host && host->upgradeAbility(h, abId));
        return 1;
    });
    bindFn("CastAbilitySlot", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        int32_t slot = static_cast<int32_t>(luaL_checkinteger(L, 2));
        float x = lua_gettop(L) >= 3 ? static_cast<float>(luaL_checknumber(L, 3)) : 0.0f;
        float y = lua_gettop(L) >= 4 ? static_cast<float>(luaL_checknumber(L, 4)) : 0.0f;
        lua_pushboolean(L, host && host->castAbilitySlot(h, slot, x, y));
        return 1;
    });
    bindFn("LearnTalent", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        const char* talId = luaL_checkstring(L, 2);
        lua_pushboolean(L, host && host->learnTalent(h, talId));
        return 1;
    });
    bindFn("GetTalentRank", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        const char* talId = luaL_checkstring(L, 2);
        lua_pushinteger(L, host ? host->getTalentRank(h, talId) : 0);
        return 1;
    });
    bindFn("GetCollisionCount", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        lua_pushinteger(L, host ? static_cast<lua_Integer>(host->lastTickCollisionCount()) : 0);
        return 1;
    });
    bindFn("EquipFromInventory", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        int32_t invSlot = static_cast<int32_t>(luaL_checkinteger(L, 2));
        lua_pushboolean(L, host && host->equipFromInventory(h, invSlot));
        return 1;
    });
    bindFn("EquipItem", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        const char* itemId = luaL_checkstring(L, 2);
        lua_pushboolean(L, host && host->equipItemDirect(h, itemId));
        return 1;
    });
    bindFn("UnequipSlot", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        int32_t slot = static_cast<int32_t>(luaL_checkinteger(L, 2));
        lua_pushboolean(L, host && host->unequipSlot(h, slot));
        return 1;
    });
    bindFn("EnchantSlot", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        int32_t slot = static_cast<int32_t>(luaL_checkinteger(L, 2));
        const char* enchId = luaL_checkstring(L, 3);
        lua_pushboolean(L, host && host->enchantEquipSlot(h, slot, enchId));
        return 1;
    });
    // ---- v37: Reputation / Mount / Glyph / Rune API ----
    bindFn("GetReputation", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        int32_t player = static_cast<int32_t>(luaL_checkinteger(L, 1));
        const char* fid = luaL_checkstring(L, 2);
        lua_pushinteger(L, host ? host->getReputation(player, fid) : 0);
        return 1;
    });
    bindFn("AddReputation", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        int32_t player = static_cast<int32_t>(luaL_checkinteger(L, 1));
        const char* fid = luaL_checkstring(L, 2);
        int32_t delta = static_cast<int32_t>(luaL_checkinteger(L, 3));
        lua_pushboolean(L, host && host->addReputation(player, fid, delta));
        return 1;
    });
    bindFn("SetReputation", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        int32_t player = static_cast<int32_t>(luaL_checkinteger(L, 1));
        const char* fid = luaL_checkstring(L, 2);
        int32_t value = static_cast<int32_t>(luaL_checkinteger(L, 3));
        lua_pushboolean(L, host && host->setReputation(player, fid, value));
        return 1;
    });
    bindFn("GetReputationStanding", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        int32_t player = static_cast<int32_t>(luaL_checkinteger(L, 1));
        const char* fid = luaL_checkstring(L, 2);
        lua_pushinteger(L, host ? host->getReputationStanding(player, fid) : 3);
        return 1;
    });
    bindFn("LearnMount", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        int32_t player = static_cast<int32_t>(luaL_checkinteger(L, 1));
        const char* mid = luaL_checkstring(L, 2);
        lua_pushboolean(L, host && host->learnMount(player, mid));
        return 1;
    });
    bindFn("HasMount", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        int32_t player = static_cast<int32_t>(luaL_checkinteger(L, 1));
        const char* mid = luaL_checkstring(L, 2);
        lua_pushboolean(L, host && host->hasMount(player, mid));
        return 1;
    });
    bindFn("ToggleMount", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        const char* mid = (lua_gettop(L) >= 2 && !lua_isnil(L, 2)) ? luaL_checkstring(L, 2) : "";
        lua_pushboolean(L, host && host->toggleMount(h, mid));
        return 1;
    });
    bindFn("Dismount", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        lua_pushboolean(L, host && host->dismountHero(h, true));
        return 1;
    });
    bindFn("IsMounted", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        lua_pushboolean(L, host && host->isMounted(h));
        return 1;
    });
    bindFn("LearnGlyph", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        const char* gid = luaL_checkstring(L, 2);
        lua_pushboolean(L, host && host->learnGlyph(h, gid));
        return 1;
    });
    bindFn("InscribeGlyph", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        int32_t slot = static_cast<int32_t>(luaL_checkinteger(L, 2));
        const char* gid = luaL_checkstring(L, 3);
        lua_pushboolean(L, host && host->inscribeGlyph(h, slot, gid));
        return 1;
    });
    bindFn("HasGlyph", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        const char* gid = luaL_checkstring(L, 2);
        lua_pushboolean(L, host && host->hasGlyph(h, gid));
        return 1;
    });
    bindFn("SocketRune", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        int32_t equipSlot = static_cast<int32_t>(luaL_checkinteger(L, 2));
        const char* rid = luaL_checkstring(L, 3);
        lua_pushboolean(L, host && host->socketRune(h, equipSlot, rid));
        return 1;
    });
    bindFn("RemoveRune", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        int32_t equipSlot = static_cast<int32_t>(luaL_checkinteger(L, 2));
        int32_t socketIdx = static_cast<int32_t>(luaL_checkinteger(L, 3));
        lua_pushboolean(L, host && host->removeRune(h, equipSlot, socketIdx));
        return 1;
    });
    bindFn("HasRune", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        int32_t equipSlot = static_cast<int32_t>(luaL_checkinteger(L, 2));
        lua_pushboolean(L, host && host->hasRune(h, equipSlot));
        return 1;
    });
    bindFn("GetUnitDps", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        lua_pushnumber(L, host ? host->getUnitDps(h) : 0.0);
        return 1;
    });
    bindFn("GetActiveSetPieces", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        const char* setId = luaL_checkstring(L, 2);
        lua_pushinteger(L, host ? host->getActiveSetPieces(h, setId) : 0);
        return 1;
    });
    bindFn("GetUnitAIState", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        std::string st = host ? host->getUnitAIState(h) : "Idle";
        lua_pushstring(L, st.c_str());
        return 1;
    });
    bindFn("DealDamageTyped", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto src = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        auto dst = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 2)));
        float amt = static_cast<float>(luaL_checknumber(L, 3));
        int32_t dt = static_cast<int32_t>(luaL_checkinteger(L, 4));
        if (host) host->dealDamageTyped(src, dst, amt, dt);
        return 0;
    });
    bindFn("DealSchoolDamage", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto src = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        auto dst = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 2)));
        float amt = static_cast<float>(luaL_checknumber(L, 3));
        int32_t school = static_cast<int32_t>(luaL_checkinteger(L, 4));
        if (host) host->dealSchoolDamage(src, dst, amt, school);
        return 0;
    });
    bindFn("BlinkUnit", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        float x = static_cast<float>(luaL_checknumber(L, 2));
        float y = static_cast<float>(luaL_checknumber(L, 3));
        lua_pushboolean(L, host && host->blinkUnit(h, x, y));
        return 1;
    });
    bindFn("PolymorphUnit", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        float dur = lua_gettop(L) >= 2 ? static_cast<float>(luaL_checknumber(L, 2)) : 5.0f;
        lua_pushboolean(L, host && host->polymorphUnit(h, dur));
        return 1;
    });
    bindFn("IsUnitPolymorphed", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        lua_pushboolean(L, host && host->isUnitPolymorphed(h));
        return 1;
    });
    bindFn("IsUnitRooted", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        lua_pushboolean(L, host && host->isUnitRooted(h));
        return 1;
    });
    bindFn("GetItemRarity", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        const char* itemId = luaL_checkstring(L, 1);
        lua_pushinteger(L, host ? host->getItemRarity(itemId) : 0);
        return 1;
    });
    bindFn("GetItemLevel", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        const char* itemId = luaL_checkstring(L, 1);
        lua_pushinteger(L, host ? host->getItemLevel(itemId) : 1);
        return 1;
    });
    bindFn("PlaySpellVfx", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        const char* vfx = luaL_checkstring(L, 1);
        float x = static_cast<float>(luaL_checknumber(L, 2));
        float y = static_cast<float>(luaL_checknumber(L, 3));
        int32_t school = lua_gettop(L) >= 4 ? static_cast<int32_t>(luaL_checkinteger(L, 4)) : 1;
        float r = lua_gettop(L) >= 5 ? static_cast<float>(luaL_checknumber(L, 5)) : 3.2f;
        if (host) host->playSpellVfx(vfx, x, y, school, r);
        return 0;
    });
    bindFn("SpawnHeroClass", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        int32_t owner = static_cast<int32_t>(luaL_checkinteger(L, 1));
        const char* cls = luaL_checkstring(L, 2);
        float x = static_cast<float>(luaL_checknumber(L, 3));
        float y = static_cast<float>(luaL_checknumber(L, 4));
        EntityHandle h = host ? host->spawnHeroClass(owner, cls, x, y) : kInvalidEntity;
        lua_pushinteger(L, static_cast<lua_Integer>(h.pack()));
        return 1;
    });
    bindFn("GetHeroClass", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        std::string cls = host ? host->getHeroClass(h) : "";
        lua_pushstring(L, cls.c_str());
        return 1;
    });
    bindFn("GetUnitResourceType", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        std::string rt = host ? host->getUnitResourceType(h) : "mana";
        lua_pushstring(L, rt.c_str());
        return 1;
    });
    bindFn("GetUnitComboPoints", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        lua_pushinteger(L, host ? host->getUnitComboPoints(h) : 0);
        return 1;
    });
    bindFn("AddUnitResource", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        float delta = static_cast<float>(luaL_checknumber(L, 2));
        if (host) host->addUnitResource(h, delta);
        return 0;
    });
    bindFn("GetGold", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        int32_t p = static_cast<int32_t>(luaL_checkinteger(L, 1));
        lua_pushinteger(L, host ? host->getGold(p) : 0);
        return 1;
    });
    bindFn("AddGold", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        int32_t p = static_cast<int32_t>(luaL_checkinteger(L, 1));
        int32_t d = static_cast<int32_t>(luaL_checkinteger(L, 2));
        if (host) host->addGold(p, d);
        return 0;
    });
    bindFn("GetLumber", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        int32_t p = static_cast<int32_t>(luaL_checkinteger(L, 1));
        lua_pushinteger(L, host ? host->getLumber(p) : 0);
        return 1;
    });
    bindFn("AddLumber", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        int32_t p = static_cast<int32_t>(luaL_checkinteger(L, 1));
        int32_t d = static_cast<int32_t>(luaL_checkinteger(L, 2));
        if (host) host->addLumber(p, d);
        return 0;
    });
    bindFn("BuyFromShop", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto buyer = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        auto shop = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 2)));
        const char* item = luaL_checkstring(L, 3);
        lua_pushboolean(L, host && host->buyFromShop(buyer, shop, item));
        return 1;
    });
    bindFn("SellToShop", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto seller = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        auto shop = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 2)));
        int32_t slot = static_cast<int32_t>(luaL_checkinteger(L, 3));
        lua_pushboolean(L, host && host->sellToShop(seller, shop, slot));
        return 1;
    });
    bindFn("RollLootTable", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        const char* lt = luaL_checkstring(L, 1);
        float x = static_cast<float>(luaL_checknumber(L, 2));
        float y = static_cast<float>(luaL_checknumber(L, 3));
        lua_pushinteger(L, host ? host->rollLootTable(lt, x, y) : 0);
        return 1;
    });
    bindFn("ReviveHero", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        int32_t p = static_cast<int32_t>(luaL_checkinteger(L, 1));
        int32_t idx = lua_gettop(L) >= 2 ? static_cast<int32_t>(luaL_checkinteger(L, 2)) : 0;
        bool pay = lua_gettop(L) >= 3 ? (lua_toboolean(L, 3) != 0) : true;
        EntityHandle h = host ? host->reviveDeadHero(p, idx, pay) : kInvalidEntity;
        lua_pushinteger(L, static_cast<lua_Integer>(h.pack()));
        return 1;
    });

    // P2: RTS Food, Worker Harvest, Build, Train, Tech Upgrades, Quests, Cinematics & Custom UI
    bindFn("GetFoodUsed", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        lua_pushinteger(L, host ? host->getFoodUsed(static_cast<int32_t>(luaL_checkinteger(L, 1))) : 0);
        return 1;
    });
    bindFn("GetFoodCap", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        lua_pushinteger(L, host ? host->getFoodCap(static_cast<int32_t>(luaL_checkinteger(L, 1))) : 0);
        return 1;
    });
    bindFn("OrderHarvest", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto w = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        auto m = lua_gettop(L) >= 2 ? EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 2))) : kInvalidEntity;
        float x = lua_gettop(L) >= 3 ? static_cast<float>(luaL_checknumber(L, 3)) : 0.0f;
        float y = lua_gettop(L) >= 4 ? static_cast<float>(luaL_checknumber(L, 4)) : 0.0f;
        lua_pushboolean(L, (host && host->orderHarvest(w, m, x, y)) ? 1 : 0);
        return 1;
    });
    bindFn("ConstructBuilding", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto w = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        const char* pid = luaL_checkstring(L, 2);
        float x = static_cast<float>(luaL_checknumber(L, 3));
        float y = static_cast<float>(luaL_checknumber(L, 4));
        EntityHandle b = host ? host->constructBuilding(w, pid, x, y) : kInvalidEntity;
        lua_pushinteger(L, static_cast<lua_Integer>(b.pack()));
        return 1;
    });
    bindFn("TrainUnit", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto b = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        const char* pid = luaL_checkstring(L, 2);
        lua_pushboolean(L, (host && host->trainUnit(b, pid)) ? 1 : 0);
        return 1;
    });
    bindFn("ResearchUpgrade", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        int32_t p = static_cast<int32_t>(luaL_checkinteger(L, 1));
        const char* uid = luaL_checkstring(L, 2);
        lua_pushboolean(L, (host && host->researchUpgrade(p, uid)) ? 1 : 0);
        return 1;
    });
    bindFn("GetUpgradeLevel", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        int32_t p = static_cast<int32_t>(luaL_checkinteger(L, 1));
        const char* uid = luaL_checkstring(L, 2);
        lua_pushinteger(L, host ? host->getUpgradeLevel(p, uid) : 0);
        return 1;
    });
    bindFn("CreateQuest", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        if (host) host->createQuest(luaL_checkstring(L, 1), luaL_checkstring(L, 2),
                                    lua_gettop(L) >= 3 ? luaL_checkstring(L, 3) : "",
                                    lua_gettop(L) >= 4 ? static_cast<int32_t>(luaL_checkinteger(L, 4)) : 200,
                                    lua_gettop(L) >= 5 ? static_cast<int32_t>(luaL_checkinteger(L, 5)) : 150);
        return 0;
    });
    bindFn("UpdateQuestObjective", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        if (host) host->updateQuestObjective(luaL_checkstring(L, 1),
                                             static_cast<int32_t>(luaL_checkinteger(L, 2)),
                                             static_cast<int32_t>(luaL_checkinteger(L, 3)));
        return 0;
    });
    bindFn("CompleteQuest", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        if (host) host->completeQuest(luaL_checkstring(L, 1));
        return 0;
    });
    bindFn("AcceptQuest", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        EntityHandle hero = kInvalidEntity;
        if (lua_gettop(L) >= 2 && !lua_isnil(L, 2)) {
            uint64_t raw = static_cast<uint64_t>(luaL_checkinteger(L, 2));
            if (raw != 0) hero = EntityHandle::unpack(raw);
        }
        lua_pushboolean(L, (host && host->acceptQuest(luaL_checkstring(L, 1), hero)) ? 1 : 0);
        return 1;
    });
    bindFn("FailQuest", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        if (host) host->failQuest(luaL_checkstring(L, 1));
        return 0;
    });
    bindFn("AddQuestObjective", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        if (host) host->addQuestObjective(luaL_checkstring(L, 1),
                                          lua_gettop(L) >= 2 ? luaL_checkstring(L, 2) : "",
                                          lua_gettop(L) >= 3 ? static_cast<int32_t>(luaL_checkinteger(L, 3)) : 1);
        return 0;
    });
    bindFn("PlayCinematic", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        lua_pushboolean(L, (host && host->playCinematic(luaL_checkstring(L, 1))) ? 1 : 0);
        return 1;
    });
    bindFn("SetUiWidgetText", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        if (host) host->setUiWidgetText(luaL_checkstring(L, 1), luaL_checkstring(L, 2));
        return 0;
    });
    bindFn("SetUiWidgetVisible", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        if (host) host->setUiWidgetVisible(luaL_checkstring(L, 1), lua_toboolean(L, 2) != 0);
        return 0;
    });
    bindFn("SetUiWidgetValue", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        if (host) host->setUiWidgetValue(luaL_checkstring(L, 1), static_cast<float>(luaL_checknumber(L, 2)));
        return 0;
    });
    // RPG World Systems: Diplomacy, Dispel, Day/Night, Weather & NPC Dialogues
    bindFn("SetAlliance", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        if (host) host->setAlliance(static_cast<int32_t>(luaL_checkinteger(L, 1)),
                                    static_cast<int32_t>(luaL_checkinteger(L, 2)),
                                    luaL_checkstring(L, 3));
        return 0;
    });
    bindFn("AreAllies", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        bool ok = host && host->areAllies(static_cast<int32_t>(luaL_checkinteger(L, 1)),
                                          static_cast<int32_t>(luaL_checkinteger(L, 2)));
        lua_pushboolean(L, ok ? 1 : 0);
        return 1;
    });
    bindFn("DispelBuffs", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto u = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        bool harmful = lua_gettop(L) >= 2 ? (lua_toboolean(L, 2) != 0) : true;
        lua_pushinteger(L, host ? host->dispelBuffs(u, harmful) : 0);
        return 1;
    });
    bindFn("GetTimeOfDay", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        lua_pushnumber(L, host ? host->getTimeOfDay() : 10.0);
        return 1;
    });
    bindFn("SetTimeOfDay", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        if (host) host->setTimeOfDay(static_cast<float>(luaL_checknumber(L, 1)));
        return 0;
    });
    bindFn("IsNightTime", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        lua_pushboolean(L, (host && host->isNightTime()) ? 1 : 0);
        return 1;
    });
    bindFn("SetWeather", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        if (host) host->setWeather(luaL_checkstring(L, 1));
        return 0;
    });
    bindFn("OpenDialogue", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        const char* did = luaL_checkstring(L, 2);
        EntityHandle npc = kInvalidEntity;
        if (lua_gettop(L) >= 3 && !lua_isnil(L, 3)) {
            uint64_t raw = static_cast<uint64_t>(luaL_checkinteger(L, 3));
            if (raw != 0) npc = EntityHandle::unpack(raw);
        }
        lua_pushboolean(L, (host && host->openDialogue(h, did, npc)) ? 1 : 0);
        return 1;
    });
    bindFn("EnterRandomDungeon", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        int32_t theme = static_cast<int32_t>(luaL_checkinteger(L, 1));
        int32_t level = static_cast<int32_t>(luaL_checkinteger(L, 2));
        int32_t diff  = lua_gettop(L) >= 3 ? static_cast<int32_t>(luaL_checkinteger(L, 3)) : 0;
        uint32_t aff  = lua_gettop(L) >= 4 ? static_cast<uint32_t>(luaL_checkinteger(L, 4)) : 0u;
        uint64_t seed = lua_gettop(L) >= 5 ? static_cast<uint64_t>(luaL_checkinteger(L, 5)) : 20261225ULL;
        lua_pushboolean(L, (host && host->enterRandomDungeon(theme, level, diff, aff, seed)) ? 1 : 0);
        return 1;
    });
    bindFn("GetDungeonLevel", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        lua_pushinteger(L, host ? host->getDungeonLevel() : 0);
        return 1;
    });
    bindFn("GetDungeonProgress", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        lua_pushinteger(L, host ? host->getDungeonKilledCount() : 0);
        lua_pushinteger(L, host ? host->getDungeonTotalCount() : 0);
        return 2;
    });
    bindFn("GetDungeonTotalCount", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        lua_pushinteger(L, host ? host->getDungeonTotalCount() : 0);
        return 1;
    });

    // Deterministic Spatial Queries
    bindFn("GetUnitsInRange", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        float x = static_cast<float>(luaL_checknumber(L, 1));
        float y = static_cast<float>(luaL_checknumber(L, 2));
        float r = static_cast<float>(luaL_checknumber(L, 3));
        int32_t ownerFilter = lua_gettop(L) >= 4 ? static_cast<int32_t>(luaL_checkinteger(L, 4)) : -1;
        lua_newtable(L);
        if (host) {
            auto list = host->getUnitsInRange(x, y, r, ownerFilter);
            for (std::size_t i = 0; i < list.size(); ++i) {
                lua_pushinteger(L, static_cast<lua_Integer>(list[i].pack()));
                lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
            }
        }
        return 1;
    });

    // Unit tags & tech availability
    bindFn("GetUnitByTag", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        const char* tag = luaL_checkstring(L, 1);
        EntityHandle h = host ? host->getUnitByTag(tag) : kInvalidEntity;
        lua_pushinteger(L, static_cast<lua_Integer>(h.pack()));
        return 1;
    });
    bindFn("GetUnitsByTag", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        const char* tag = luaL_checkstring(L, 1);
        lua_newtable(L);
        if (host) {
            auto list = host->getUnitsByTag(tag);
            for (std::size_t i = 0; i < list.size(); ++i) {
                lua_pushinteger(L, static_cast<lua_Integer>(list[i].pack()));
                lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
            }
        }
        return 1;
    });
    bindFn("SetUnitTag", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        EntityHandle h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        std::string tag = luaL_checkstring(L, 2);
        lua_pushboolean(L, (host && host->setUnitTag(h, tag)) ? 1 : 0);
        return 1;
    });
    bindFn("GetUnitTag", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        EntityHandle h = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        std::string tag = host ? host->getUnitTag(h) : std::string{};
        lua_pushstring(L, tag.c_str());
        return 1;
    });
    bindFn("SetTechAvailability", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        int32_t player = static_cast<int32_t>(luaL_checkinteger(L, 1));
        std::string protoId = luaL_checkstring(L, 2);
        bool available = lua_toboolean(L, 3) != 0;
        if (host) host->setTechAvailability(player, protoId, available);
        return 0;
    });
    bindFn("IsTechAvailable", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        int32_t player = static_cast<int32_t>(luaL_checkinteger(L, 1));
        const char* protoId = luaL_checkstring(L, 2);
        lua_pushboolean(L, (host && host->isTechAvailable(player, protoId)) ? 1 : 0);
        return 1;
    });
    // Unit groups: plain Lua arrays, usable by ForEachUnit / action.unit_group_*.
    bindFn("CreateUnitGroup", [](lua_State* L) -> int {
        const char* name = luaL_checkstring(L, 1);
        ResetUnitGroup(L, name);
        return 0;
    });
    bindFn("UnitGroupAdd", [](lua_State* L) -> int {
        const char* name = luaL_checkstring(L, 1);
        lua_Integer unit = luaL_checkinteger(L, 2);
        PushUnitGroup(L, name);
        const int group = lua_gettop(L);
        if (!UnitGroupContains(L, group, unit)) {
            lua_pushinteger(L, unit);
            lua_rawseti(L, group, static_cast<lua_Integer>(luaL_len(L, group) + 1));
        }
        lua_pop(L, 1);
        return 0;
    });
    bindFn("UnitGroupRemove", [](lua_State* L) -> int {
        const char* name = luaL_checkstring(L, 1);
        lua_Integer unit = luaL_checkinteger(L, 2);
        PushUnitGroup(L, name);
        const int group = lua_gettop(L);
        const lua_Integer n = static_cast<lua_Integer>(luaL_len(L, group));
        for (lua_Integer i = n; i >= 1; --i) {
            lua_rawgeti(L, group, i);
            const bool hit = lua_isinteger(L, -1) && lua_tointeger(L, -1) == unit;
            lua_pop(L, 1);
            if (!hit) continue;
            lua_getglobal(L, "table");
            lua_getfield(L, -1, "remove");
            lua_pushvalue(L, group);
            lua_pushinteger(L, i);
            lua_call(L, 2, 0);
            lua_pop(L, 1); // table lib
        }
        lua_pop(L, 1); // group
        return 0;
    });
    bindFn("UnitGroupClear", [](lua_State* L) -> int {
        const char* name = luaL_checkstring(L, 1);
        ResetUnitGroup(L, name);
        return 0;
    });
    bindFn("UnitGroupAddInRange", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        const char* name = luaL_checkstring(L, 1);
        float x = static_cast<float>(luaL_checknumber(L, 2));
        float y = static_cast<float>(luaL_checknumber(L, 3));
        float r = static_cast<float>(luaL_checknumber(L, 4));
        int32_t owner = lua_gettop(L) >= 5 ? static_cast<int32_t>(luaL_checkinteger(L, 5)) : -1;
        PushUnitGroup(L, name);
        const int group = lua_gettop(L);
        if (host) {
            for (const auto& h : host->getUnitsInRange(x, y, r, owner)) {
                const lua_Integer unit = static_cast<lua_Integer>(h.pack());
                if (UnitGroupContains(L, group, unit)) continue;
                lua_pushinteger(L, unit);
                lua_rawseti(L, group, static_cast<lua_Integer>(luaL_len(L, group) + 1));
            }
        }
        lua_pop(L, 1);
        return 0;
    });
    bindFn("GetUnitGroup", [](lua_State* L) -> int {
        const char* name = luaL_checkstring(L, 1);
        PushUnitGroup(L, name);
        return 1;
    });
    bindFn("GetUnitGroupCount", [](lua_State* L) -> int {
        const char* name = luaL_checkstring(L, 1);
        PushUnitGroup(L, name);
        lua_pushinteger(L, static_cast<lua_Integer>(luaL_len(L, -1)));
        lua_remove(L, -2);
        return 1;
    });
    bindFn("GetRegionCenterX", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        const char* rid = luaL_checkstring(L, 1);
        float x = 0.0f, y = 0.0f;
        if (host) host->getRegionCenter(rid, x, y);
        lua_pushnumber(L, x);
        return 1;
    });
    bindFn("GetRegionCenterY", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        const char* rid = luaL_checkstring(L, 1);
        float x = 0.0f, y = 0.0f;
        if (host) host->getRegionCenter(rid, x, y);
        lua_pushnumber(L, y);
        return 1;
    });

    // Score, Time, RNG & Visual Feedback
    bindFn("AddScore", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        int32_t player = static_cast<int32_t>(luaL_checkinteger(L, 1));
        int32_t delta = static_cast<int32_t>(luaL_checkinteger(L, 2));
        if (host) host->addScore(player, delta);
        return 0;
    });
    bindFn("GetScore", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        int32_t player = static_cast<int32_t>(luaL_checkinteger(L, 1));
        lua_pushinteger(L, host ? host->getScore(player) : 0);
        return 1;
    });
    bindFn("GetTickCount", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        lua_pushinteger(L, host ? static_cast<lua_Integer>(host->currentTick()) : 0);
        return 1;
    });
    bindFn("RandomFloat", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        float lo = static_cast<float>(luaL_checknumber(L, 1));
        float hi = static_cast<float>(luaL_checknumber(L, 2));
        lua_pushnumber(L, host ? host->randomFloat(lo, hi) : lo);
        return 1;
    });
    bindFn("ShowFloatingText", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        const char* text = luaL_checkstring(L, 1);
        float x = static_cast<float>(luaL_checknumber(L, 2));
        float y = static_cast<float>(luaL_checknumber(L, 3));
        if (host) host->showFloatingText(text, x, y);
        return 0;
    });
    bindFn("PlayEffect", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        const char* fx = luaL_checkstring(L, 1);
        float x = static_cast<float>(luaL_checknumber(L, 2));
        float y = static_cast<float>(luaL_checknumber(L, 3));
        if (host) host->playEffect(fx, x, y);
        return 0;
    });
    bindFn("SpawnDestructible", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        const char* protoId = luaL_checkstring(L, 1);
        float x = static_cast<float>(luaL_checknumber(L, 2));
        float y = static_cast<float>(luaL_checknumber(L, 3));
        const char* customId = (lua_gettop(L) >= 4 && !lua_isnil(L, 4)) ? luaL_checkstring(L, 4) : "";
        std::string id = host ? host->spawnDestructibleFromProto(protoId, x, y, customId) : std::string{};
        lua_pushlstring(L, id.data(), id.size());
        return 1;
    });
    bindFn("DamageInteractable", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        const char* interId = luaL_checkstring(L, 1);
        float dmg = static_cast<float>(luaL_checknumber(L, 2));
        EntityHandle attacker = (lua_gettop(L) >= 3 && !lua_isnil(L, 3))
                                ? EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 3)))
                                : kInvalidEntity;
        lua_pushboolean(L, (host && host->damageInteractable(interId, dmg, attacker)) ? 1 : 0);
        return 1;
    });
    bindFn("OrderAttackInteractable", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        EntityHandle unit = EntityHandle::unpack(static_cast<uint64_t>(luaL_checkinteger(L, 1)));
        const char* interId = luaL_checkstring(L, 2);
        if (host) host->orderAttackInteractable(unit, interId);
        return 0;
    });
    bindFn("SpawnProjectile", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        const char* protoId = luaL_checkstring(L, 1);
        EntityHandle source = EntityHandle::unpack(static_cast<uint64_t>(luaL_optinteger(L, 2, 0)));
        EntityHandle target = EntityHandle::unpack(static_cast<uint64_t>(luaL_optinteger(L, 3, 0)));
        float tx = static_cast<float>(luaL_checknumber(L, 4));
        float ty = static_cast<float>(luaL_checknumber(L, 5));
        float dmg = static_cast<float>(luaL_checknumber(L, 6));
        int32_t schoolIdx = static_cast<int32_t>(luaL_optinteger(L, 7, 0));
        uint64_t pid = host ? host->spawnProjectileFromProto(protoId, source, target, tx, ty, dmg, schoolIdx) : 0;
        lua_pushinteger(L, static_cast<lua_Integer>(pid));
        return 1;
    });
    bindFn("PlaySound", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        const char* soundId = luaL_checkstring(L, 1);
        if (lua_gettop(L) == 1) {
            if (host) host->playSoundProto(soundId, 0.0f, 0.0f, true);
        } else {
            float x = static_cast<float>(luaL_optnumber(L, 2, 0.0));
            float y = static_cast<float>(luaL_optnumber(L, 3, 0.0));
            bool force2D = (lua_gettop(L) >= 4) ? (lua_toboolean(L, 4) != 0) : false;
            if (host) host->playSoundProto(soundId, x, y, force2D);
        }
        return 0;
    });
    // ==== AI takeover & AI control API =====================================================
    // Engine.RegisterAI([scope,] fn): fn(unit, kind) -> true takes over the built-in AI for this think.
    // scope = prototype id | "monster" | "boss" | "hero" | "companion" | "*" (default).
    bindFn("RegisterAI", [](lua_State* L) -> int {
        if (lua_type(L, 1) == LUA_TFUNCTION) {
            lua_pushstring(L, "*");
            lua_insert(L, 1);
        }
        std::string scope(luaL_checkstring(L, 1));
        luaL_checktype(L, 2, LUA_TFUNCTION);
        if (scope.empty()) scope = "*";
        return GetVM(L)->onRegisterEvent(L, "AIThink", scope);
    });
    bindFn("SetAIProfile", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        const char* p = luaL_checkstring(L, 2);
        lua_pushboolean(L, host && host->setUnitAIProfile(h, p));
        return 1;
    });
    bindFn("GetAIProfile", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        lua_pushstring(L, host ? host->getUnitAIProfile(h).c_str() : "");
        return 1;
    });
    bindFn("SetUnitAIScript", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        const char* tag = lua_isnoneornil(L, 2) ? "" : luaL_checkstring(L, 2);
        lua_pushboolean(L, host && host->setUnitAIScript(h, tag));
        return 1;
    });
    bindFn("GetUnitAIScript", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        lua_pushstring(L, host ? host->getUnitAIScript(h).c_str() : "");
        return 1;
    });
    bindFn("SetAIState", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        const char* s = luaL_checkstring(L, 2);
        lua_pushboolean(L, host && host->setUnitAIState(h, s));
        return 1;
    });
    bindFn("SetAIHome", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        float x = static_cast<float>(luaL_checknumber(L, 2));
        float y = static_cast<float>(luaL_checknumber(L, 3));
        lua_pushboolean(L, host && host->setAIHome(h, x, y));
        return 1;
    });
    bindFn("GetAIHomeX", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        float x = 0.0f, y = 0.0f;
        if (host) host->getAIHome(h, x, y);
        lua_pushnumber(L, x);
        return 1;
    });
    bindFn("GetAIHomeY", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        float x = 0.0f, y = 0.0f;
        if (host) host->getAIHome(h, x, y);
        lua_pushnumber(L, y);
        return 1;
    });
    bindFn("SetAILeashRange", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        float r = static_cast<float>(luaL_checknumber(L, 2));
        lua_pushboolean(L, host && host->setAILeashRange(h, r));
        return 1;
    });
    bindFn("GetAILeashRange", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        lua_pushnumber(L, host ? host->getAILeashRange(h) : 0.0);
        return 1;
    });
    bindFn("SetAIFleeHpRatio", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        float r = static_cast<float>(luaL_checknumber(L, 2));
        lua_pushboolean(L, host && host->setAIFleeHpRatio(h, r));
        return 1;
    });
    bindFn("AddThreat", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        auto attacker = ArgUnit(L, 2);
        float amount = static_cast<float>(luaL_checknumber(L, 3));
        if (host) host->addAIThreat(h, attacker, amount);
        return 0;
    });
    bindFn("ClearThreat", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        if (host) host->clearAIThreat(h);
        return 0;
    });
    bindFn("GetThreat", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        auto attacker = ArgUnit(L, 2);
        lua_pushnumber(L, host ? host->getAIThreat(h, attacker) : 0.0);
        return 1;
    });
    bindFn("GetThreatTarget", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        EntityHandle t = host ? host->getAIThreatTarget(h) : kInvalidEntity;
        lua_pushinteger(L, static_cast<lua_Integer>(t.pack()));
        return 1;
    });
    // Engine.SetAIPatrol(unit, {x1, y1, x2, y2, ...} | {{x1, y1}, ...} | "x1,y1;x2,y2;..."); nil/{}/"" clears the route.
    bindFn("SetAIPatrol", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        std::vector<float> pts;
        if (!lua_isnoneornil(L, 2)) {
            if (lua_type(L, 2) == LUA_TSTRING) {
                const char* s = lua_tostring(L, 2);
                std::string str = s ? s : "";
                std::size_t pos = 0;
                while (pos < str.size() && pts.size() < 256) {
                    std::size_t semi = str.find(';', pos);
                    std::string seg = (semi == std::string::npos) ? str.substr(pos) : str.substr(pos, semi - pos);
                    std::size_t comma = seg.find(',');
                    if (comma != std::string::npos) {
                        try {
                            float px = std::stof(seg.substr(0, comma));
                            float py = std::stof(seg.substr(comma + 1));
                            pts.push_back(px);
                            pts.push_back(py);
                        } catch (...) {}
                    }
                    if (semi == std::string::npos) break;
                    pos = semi + 1;
                }
            } else {
                luaL_checktype(L, 2, LUA_TTABLE);
                const lua_Integer n = std::min<lua_Integer>(static_cast<lua_Integer>(lua_rawlen(L, 2)), 256);
                for (lua_Integer i = 1; i <= n; ++i) {
                    lua_rawgeti(L, 2, i);
                    if (lua_istable(L, -1)) {
                        lua_rawgeti(L, -1, 1);
                        lua_rawgeti(L, -2, 2);
                        pts.push_back(static_cast<float>(lua_tonumber(L, -2)));
                        pts.push_back(static_cast<float>(lua_tonumber(L, -1)));
                        lua_pop(L, 2);
                    } else if (lua_isnumber(L, -1)) {
                        pts.push_back(static_cast<float>(lua_tonumber(L, -1)));
                    }
                    lua_pop(L, 1);
                }
                if (pts.size() % 2 != 0) pts.pop_back();
            }
        }
        lua_pushboolean(L, host && host->setAIPatrol(h, pts));
        return 1;
    });
    bindFn("SetAIEnraged", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        bool on = lua_isnoneornil(L, 2) ? true : (lua_toboolean(L, 2) != 0);
        lua_pushboolean(L, host && host->setAIEnraged(h, on));
        return 1;
    });
    bindFn("IsAIEnraged", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        lua_pushboolean(L, host && host->isAIEnraged(h));
        return 1;
    });
    bindFn("GetUnitTarget", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        EntityHandle t = host ? host->getUnitTarget(h) : kInvalidEntity;
        lua_pushinteger(L, static_cast<lua_Integer>(t.pack()));
        return 1;
    });
    bindFn("SetUnitTarget", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        auto t = ArgUnit(L, 2);
        lua_pushboolean(L, host && host->setUnitTarget(h, t));
        return 1;
    });
    bindFn("GetUnitAttackRange", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        lua_pushnumber(L, host ? host->getUnitAttackRange(h) : 0.0);
        return 1;
    });
    bindFn("GetUnitAcquireRange", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        lua_pushnumber(L, host ? host->getUnitAcquireRange(h) : 0.0);
        return 1;
    });
    bindFn("FindNearestEnemy", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        float r = static_cast<float>(luaL_checknumber(L, 2));
        EntityHandle t = host ? host->findNearestEnemy(h, r) : kInvalidEntity;
        lua_pushinteger(L, static_cast<lua_Integer>(t.pack()));
        return 1;
    });
    bindFn("GetEnemiesInRange", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        float r = static_cast<float>(luaL_checknumber(L, 2));
        lua_newtable(L);
        if (!host) return 1;
        lua_Integer i = 1;
        for (EntityHandle t : host->getEnemiesInRange(h, r)) {
            lua_pushinteger(L, static_cast<lua_Integer>(t.pack()));
            lua_rawseti(L, -2, i++);
        }
        return 1;
    });
    bindFn("IsUnitStunned", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        lua_pushboolean(L, host && host->isUnitStunned(ArgUnit(L, 1)));
        return 1;
    });
    bindFn("IsUnitSilenced", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        lua_pushboolean(L, host && host->isUnitSilenced(ArgUnit(L, 1)));
        return 1;
    });
    bindFn("IsUnitCasting", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        lua_pushboolean(L, host && host->isUnitCasting(ArgUnit(L, 1)));
        return 1;
    });
    bindFn("GetUnitAbilityCount", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        lua_pushinteger(L, host ? host->getUnitAbilityCount(ArgUnit(L, 1)) : 0);
        return 1;
    });
    bindFn("GetUnitAbilityId", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        int32_t slot = static_cast<int32_t>(luaL_checkinteger(L, 2));
        lua_pushstring(L, host ? host->getUnitAbilityId(h, slot).c_str() : "");
        return 1;
    });
    bindFn("GetUnitAbilityCooldown", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        int32_t slot = static_cast<int32_t>(luaL_checkinteger(L, 2));
        lua_pushnumber(L, host ? host->getUnitAbilityCooldown(h, slot) : 0.0);
        return 1;
    });
    bindFn("IsAbilityReady", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        int32_t slot = static_cast<int32_t>(luaL_checkinteger(L, 2));
        lua_pushboolean(L, host && host->isAbilitySlotReady(h, slot));
        return 1;
    });
    bindFn("CastAbilitySlotOnUnit", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        int32_t slot = static_cast<int32_t>(luaL_checkinteger(L, 2));
        auto t = ArgUnit(L, 3);
        lua_pushboolean(L, host && host->castAbilitySlotOnUnit(h, slot, t));
        return 1;
    });
    bindFn("GetUnitOrder", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        lua_pushstring(L, host ? host->getUnitOrderKind(h).c_str() : "Idle");
        return 1;
    });
    bindFn("AutoCastAbilities", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        auto h = ArgUnit(L, 1);
        auto t = ArgUnit(L, 2);
        lua_pushboolean(L, host && host->autoCastAbilities(h, t));
        return 1;
    });
    bindFn("HeroAutoManage", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        lua_pushboolean(L, host && host->heroAutoManage(ArgUnit(L, 1)));
        return 1;
    });
    bindFn("SetHeroAutoAI", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        int32_t player = static_cast<int32_t>(luaL_checkinteger(L, 1));
        bool on = lua_isnoneornil(L, 2) ? true : (lua_toboolean(L, 2) != 0);
        if (host) host->setHeroAutoAI(player, on);
        return 0;
    });
    bindFn("IsHeroAutoAI", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        int32_t player = static_cast<int32_t>(luaL_checkinteger(L, 1));
        lua_pushboolean(L, host && host->isHeroAutoAIEnabled(player));
        return 1;
    });
    bindFn("GetPlayerHandicap", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        int32_t player = static_cast<int32_t>(luaL_checkinteger(L, 1));
        lua_pushinteger(L, host ? host->getPlayerHandicap(player) : 100);
        return 1;
    });
    bindFn("GetPlayerRace", [](lua_State* L) -> int {
        auto* host = GetVM(L)->host();
        int32_t player = static_cast<int32_t>(luaL_checkinteger(L, 1));
        std::string r = host ? host->getPlayerRace(player) : std::string("human");
        lua_pushlstring(L, r.data(), r.size());
        return 1;
    });

    bindFn("Log", [](lua_State* L) -> int {
        const char* msg = luaL_checkstring(L, 1);
        Logger::Instance().info("Lua", "{}", msg);
        return 0;
    });

    lua_setglobal(L_, "Engine");
}

int LuaSandboxVM::onRegisterEvent(lua_State* L, std::string_view eventName, std::string_view filterKey) {
    lua_pushvalue(L, 2);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    std::string key(eventName);
    if (!filterKey.empty()) {
        key.push_back(':');
        key.append(filterKey);
    }
    listeners_[key].push_back({ref, currentChunkFor(L)});
    if (eventName == "AIThink") recountAIHandlers();
    return 0;
}

int LuaSandboxVM::onRegisterPeriodic(lua_State* L) {
    double intervalSec = luaL_checknumber(L, 1);
    if (!std::isfinite(intervalSec) || intervalSec <= 0.0) {
        return luaL_error(L, "Engine.RegisterPeriodic: interval must be a finite number > 0");
    }
    intervalSec = std::min(intervalSec, 86400.0);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    lua_pushvalue(L, 2);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    uint64_t ticks = std::max<uint64_t>(1, static_cast<uint64_t>(std::llround(intervalSec * kFixedTickHz)));
    uint64_t now = host_ ? host_->currentTick() : 0;
    periodics_.push_back({ref, ticks, now + ticks, currentChunkFor(L)});
    return 0;
}

void LuaSandboxVM::recountAIHandlers() {
    aiHandlerCount_ = 0;
    constexpr std::string_view kPrefix = "AIThink:";
    for (const auto& [key, entries] : listeners_) {
        if (key.size() > kPrefix.size() && std::string_view(key).substr(0, kPrefix.size()) == kPrefix) {
            aiHandlerCount_ += entries.size();
        }
    }
    // Drop fault counters of handlers that no longer exist (funcRef numbers get recycled by luaL_ref).
    for (auto it = aiFaults_.begin(); it != aiFaults_.end();) {
        bool alive = false;
        for (const auto& [key, entries] : listeners_) {
            for (const auto& e : entries) {
                if (e.funcRef == it->first) { alive = true; break; }
            }
            if (alive) break;
        }
        it = alive ? std::next(it) : aiFaults_.erase(it);
    }
}

bool LuaSandboxVM::invokeAIHandlers(std::string_view aiScript, std::string_view protoId,
                                    std::span<const std::string_view> categories,
                                    EntityHandle unit, int32_t owner) {
    if (!L_ || aiHandlerCount_ == 0) return false;

    EventContext ctx;
    ctx.eventName = "OnAIThink";
    ctx.triggeringUnit = unit;
    ctx.triggeringPlayer = owner;
    const std::string_view kind = categories.empty() ? std::string_view("monster") : categories.front();

    // Priority: explicit ai_script tag > exact prototype id > category (most specific first) > wildcard.
    // Stack-allocated scope list + reused key buffer eliminates per-think heap churn.
    std::string_view scopes[16];
    std::size_t scopeCount = 0;
    auto pushUniqueScope = [&](std::string_view sc) {
        if (sc.empty() || scopeCount >= 16) return;
        for (std::size_t i = 0; i < scopeCount; ++i) {
            if (scopes[i] == sc) return;
        }
        scopes[scopeCount++] = sc;
    };
    pushUniqueScope(aiScript);
    pushUniqueScope(protoId);
    for (std::string_view c : categories) pushUniqueScope(c);
    pushUniqueScope("*");

    std::string keyBuf;
    keyBuf.reserve(64);
    for (std::size_t si = 0; si < scopeCount; ++si) {
        keyBuf.assign("AIThink:");
        keyBuf.append(scopes[si]);
        auto it = listeners_.find(keyBuf);
        if (it == listeners_.end()) continue;
        // Handlers may register more handlers (or hot-reload) while running: iterate a copy.
        const std::vector<ListenerEntry> snapshot = it->second;
        for (const auto& entry : snapshot) {
            if (auto f = aiFaults_.find(entry.funcRef); f != aiFaults_.end() && f->second >= kAiHandlerMaxFaults) {
                continue;
            }
            if (runAIListener(entry.funcRef, entry.chunk, ctx, unit, kind)) return true;
        }
    }
    return false;
}

bool LuaSandboxVM::runAIListener(int funcRef, const std::string& chunk, const EventContext& ctx,
                                 EntityHandle unit, std::string_view kind) {
    if (memUsedBytes_ + 64 * 1024 > config_.maxMemoryBytes) {
        recordError(L_, "Lua memory quota exhausted; AI handler skipped");
        return false;
    }

    // Reuse a persistent coroutine for synchronous AI thinks (zero lua_newthread/luaL_ref churn).
    // If re-entered recursively, fall back to a temporary thread.
    const bool reusePool = !aiThreadBusy_;
    lua_State* thread = nullptr;
    int threadRef = LUA_NOREF;
    if (reusePool) {
        if (!aiThread_) {
            aiThread_ = lua_newthread(L_);
            aiThreadRef_ = luaL_ref(L_, LUA_REGISTRYINDEX);
        }
        thread = aiThread_;
        threadRef = LUA_NOREF; // owned by aiThreadRef_, not destroyCoroutine()
        aiThreadBusy_ = true;
        lua_settop(thread, 0);
    } else {
        thread = lua_newthread(L_);
        threadRef = luaL_ref(L_, LUA_REGISTRYINDEX);
    }

    lua_rawgeti(L_, LUA_REGISTRYINDEX, funcRef);
    lua_xmove(L_, thread, 1);
    lua_pushinteger(thread, static_cast<lua_Integer>(unit.pack()));
    lua_pushlstring(thread, kind.data(), kind.size());

    const uint64_t seq = nextSeqId_++;
    {
        CoroutineRecord& rec = coroutines_[seq];
        rec.seqId = seq;
        rec.thread = thread;
        rec.registryRef = threadRef;
        rec.ctx = ctx;
        rec.sync = true;
        rec.instrLimit = std::min(kAiHandlerInstrBudget, config_.maxInstructionsPerResume);
        rec.chunk = chunk;
    }
    threadToSeq_[thread] = seq;
    // Count hook only (quota); never a line hook, so debugger breakpoints cannot stall the tick.
    lua_sethook(thread, &LuaSandboxVM::LuaDebugHook, LUA_MASKCOUNT, 1000);

    int nres = 0;
    const int status = lua_resume(thread, L_, 2, &nres);
    bool handled = false;
    bool faulted = false;
    if (status == LUA_OK) {
        if (nres > 0) {
            handled = lua_toboolean(thread, -1) != 0;
            lua_pop(thread, nres);
        }
    } else if (status == LUA_YIELD) {
        faulted = true;
        recordError(thread, "AI handler instruction quota exceeded (" +
                                std::to_string(coroutines_[seq].instrLimit) + " ops)");
    } else {
        faulted = true;
        recordError(thread, LuaErrorText(thread, -1));
    }

    lua_sethook(thread, nullptr, 0, 0);
    if (reusePool) {
        if (faulted) {
            // A hook-yield leaves Lua's internal L->allowhook == 0 (lua_closethread does not restore it);
            // discard the faulted thread so the next think allocates a fresh coroutine with hooks enabled.
            lua_closethread(thread, L_);
            if (aiThreadRef_ != LUA_NOREF) {
                luaL_unref(L_, LUA_REGISTRYINDEX, aiThreadRef_);
            }
            aiThread_ = nullptr;
            aiThreadRef_ = LUA_NOREF;
        } else {
            lua_settop(thread, 0);
        }
        aiThreadBusy_ = false;
    }
    destroyCoroutine(seq);

    if (faulted) {
        const int32_t faults = ++aiFaults_[funcRef];
        if (faults >= kAiHandlerMaxFaults) {
            recordError(L_, "AI handler disabled after " + std::to_string(faults) +
                                " consecutive faults (reload the script to re-enable)");
        }
        return false;
    }
    aiFaults_[funcRef] = 0;
    return handled;
}

int LuaSandboxVM::onLuaWait(lua_State* L) {
    double sec = luaL_checknumber(L, 1);
    if (!std::isfinite(sec) || sec < 0.0) sec = 0.0;
    sec = std::min(sec, 86400.0);
    auto it = threadToSeq_.find(L);
    if (it == threadToSeq_.end()) {
        return luaL_error(L, "Engine.Wait() can only be called inside a trigger coroutine");
    }
    auto cit = coroutines_.find(it->second);
    if (cit == coroutines_.end()) {
        return luaL_error(L, "Internal error: coroutine record missing");
    }
    if (cit->second.sync) {
        return luaL_error(L, "Engine.Wait() cannot be used inside an AI handler (it runs synchronously every think)");
    }
    uint64_t delayTicks = std::max<uint64_t>(1, static_cast<uint64_t>(std::llround(sec * kFixedTickHz)));
    uint64_t now = host_ ? host_->currentTick() : 0;
    cit->second.waiting = true;
    cit->second.wakeTick = now + delayTicks;
    wakeQueue_.push({cit->second.wakeTick, cit->second.seqId});
    return lua_yield(L, 0);
}

const EventContext* LuaSandboxVM::currentContextFor(lua_State* L) const {
    auto it = threadToSeq_.find(L);
    if (it == threadToSeq_.end()) return nullptr;
    auto cit = coroutines_.find(it->second);
    return cit != coroutines_.end() ? &cit->second.ctx : nullptr;
}

std::string LuaSandboxVM::currentChunkFor(lua_State* L) const {
    if (!activeChunk_.empty()) return activeChunk_;
    // Dynamic registrations from inside a trigger coroutine: attribute them to the chunk that spawned it,
    // otherwise purgeChunkRegistrations() can never find them on reload.
    if (auto it = threadToSeq_.find(L); it != threadToSeq_.end()) {
        if (auto cit = coroutines_.find(it->second); cit != coroutines_.end()) return cit->second.chunk;
    }
    return {};
}

void LuaSandboxVM::dispatchEvent(std::string_view eventName, const EventContext& ctx) {
    auto it = listeners_.find(std::string(eventName));
    if (it == listeners_.end()) return;
    for (const auto& entry : it->second) {
        spawnCoroutine(entry.funcRef, ctx, 0, entry.chunk);
    }
}

void LuaSandboxVM::dispatchRegionEvent(std::string_view eventName, std::string_view regionId, const EventContext& ctx) {
    std::string key = std::string(eventName) + ":" + std::string(regionId);
    if (auto it = listeners_.find(key); it != listeners_.end()) {
        for (const auto& entry : it->second) spawnCoroutine(entry.funcRef, ctx, 0, entry.chunk);
    }
    // Also notify wildcard listeners registered with empty region filter
    dispatchEvent(eventName, ctx);
}

void LuaSandboxVM::dispatchAbilityEvent(std::string_view abilityId, const EventContext& ctx) {
    std::string key = "OnAbilityCast:" + std::string(abilityId);
    if (auto it = listeners_.find(key); it != listeners_.end()) {
        for (const auto& entry : it->second) spawnCoroutine(entry.funcRef, ctx, 0, entry.chunk);
    }
    // Also notify wildcard listeners registered without an ability filter.
    dispatchEvent("OnAbilityCast", ctx);
}

void LuaSandboxVM::spawnCoroutine(int funcRef, const EventContext& ctx, int32_t depth, std::string_view chunk) {
    if (!L_) return;
    if (depth > config_.maxEventRecursionDepth) {
        recordError(L_, "Trigger recursion depth exceeded (" + std::to_string(config_.maxEventRecursionDepth) + ")");
        return;
    }
    // lua_newthread/luaL_ref run from C without an errorJmp: an allocation failure here would
    // longjmp with no handler and abort the process. Refuse when the quota is nearly exhausted.
    if (memUsedBytes_ + 64 * 1024 > config_.maxMemoryBytes) {
        recordError(L_, "Lua memory quota exhausted; event coroutine not spawned");
        return;
    }
    lua_State* thread = lua_newthread(L_);
    int threadRef = luaL_ref(L_, LUA_REGISTRYINDEX);

    lua_rawgeti(L_, LUA_REGISTRYINDEX, funcRef);
    lua_xmove(L_, thread, 1);

    uint64_t seq = nextSeqId_++;
    CoroutineRecord rec;
    rec.seqId = seq;
    rec.thread = thread;
    rec.registryRef = threadRef;
    rec.ctx = ctx;
    rec.depth = depth;
    rec.chunk = chunk.empty() ? activeChunk_ : std::string(chunk);

    coroutines_[seq] = rec;
    threadToSeq_[thread] = seq;
    readyQueue_.push_back(seq);
}

void LuaSandboxVM::updateHooksFor(lua_State* thread) {
    int mask = LUA_MASKCOUNT;
    bool needLineHook = enabledBreakpointCount_ > 0 || stepMode_ != DebugStepMode::None || pauseNextLine_;
    if (needLineHook) mask |= LUA_MASKLINE;
    lua_sethook(thread, &LuaSandboxVM::LuaDebugHook, mask, 1000);
}

void LuaSandboxVM::resumeCoroutine(uint64_t seqId) {
    auto it = coroutines_.find(seqId);
    if (it == coroutines_.end()) return;
    auto& rec = it->second;
    rec.instrCount = 0;
    rec.waiting = false;
    rec.pausedOnDebug = false;

    if (rec.quotaExceeded) {
        recordError(rec.thread, "Script instruction quota exceeded (" + std::to_string(config_.maxInstructionsPerResume) + " ops)");
        destroyCoroutine(seqId);
        return;
    }

    updateHooksFor(rec.thread);

    int nres = 0;
    int status = lua_resume(rec.thread, L_, 0, &nres);

    if (status == LUA_OK) {
        if (nres > 0) lua_pop(rec.thread, nres);
        destroyCoroutine(seqId);
    } else if (status == LUA_YIELD) {
        if (nres > 0) lua_pop(rec.thread, nres);
        // Either yielded via Engine.Wait() or non-blocking debugger breakpoint!
        if (rec.quotaExceeded) {
            recordError(rec.thread, "Script instruction quota exceeded (" + std::to_string(config_.maxInstructionsPerResume) + " ops)");
            destroyCoroutine(seqId);
        }
    } else {
        // On error nres counts the error object itself: read it before popping results.
        std::string err = LuaErrorText(rec.thread, -1);
        recordError(rec.thread, err);
        destroyCoroutine(seqId);
    }
}

void LuaSandboxVM::destroyCoroutine(uint64_t seqId) {
    auto it = coroutines_.find(seqId);
    if (it == coroutines_.end()) return;
    threadToSeq_.erase(it->second.thread);
    if (L_ && it->second.registryRef != LUA_NOREF) {
        luaL_unref(L_, LUA_REGISTRYINDEX, it->second.registryRef);
    }
    coroutines_.erase(it);
}

bool LuaSandboxVM::tickScheduler(uint64_t currentTick) {
    if (!L_) return true;
    if (debugState_ == DebugRunState::Paused) return false;

    // 1. Fire periodic timers scheduled for <= currentTick
    for (auto& p : periodics_) {
        if (currentTick >= p.nextFireTick) {
            EventContext ctx;
            ctx.eventName = "OnPeriodicTimer";
            spawnCoroutine(p.luaFuncRef, ctx, 0, p.chunk);
            // Fire at most once per tick and resync: a tick jump (save resume) must not spawn a
            // burst of catch-up coroutines.
            p.nextFireTick = currentTick + p.intervalTicks;
        }
    }

    // 2. Wake suspended Wait() coroutines in deterministic (wakeTick, seqId) order
    while (!wakeQueue_.empty() && wakeQueue_.top().wakeTick <= currentTick) {
        auto top = wakeQueue_.top();
        wakeQueue_.pop();
        if (coroutines_.contains(top.seqId)) {
            readyQueue_.push_back(top.seqId);
        }
    }

    // 3. Resume ready coroutines; stop immediately if a breakpoint pauses the VM!
    // Bounded per tick so a runaway spawn chain (RunTrigger/periodic) cannot stall the tick.
    int32_t budget = 256;
    while (!readyQueue_.empty() && budget-- > 0) {
        uint64_t seq = readyQueue_.front();
        readyQueue_.pop_front();
        resumeCoroutine(seq);
        if (debugState_ == DebugRunState::Paused) {
            return false;
        }
    }
    return true;
}

// ---- Non-Blocking Breakpoint Debugger ----
int LuaSandboxVM::GetCallStackDepth(lua_State* L) {
    int depth = 0;
    lua_Debug ar{};
    while (lua_getstack(L, depth, &ar)) ++depth;
    return depth;
}

void LuaSandboxVM::onHook(lua_State* L, int event, int line) {
    if (event == LUA_HOOKCOUNT) {
        auto it = threadToSeq_.find(L);
        if (it != threadToSeq_.end()) {
            auto cit = coroutines_.find(it->second);
            if (cit == coroutines_.end()) return;
            auto& rec = cit->second;
            rec.instrCount += 1000;
            const int32_t instrLimit = rec.instrLimit > 0 ? rec.instrLimit : config_.maxInstructionsPerResume;
            if (rec.instrCount > instrLimit) {
                rec.quotaExceeded = true;
                if (lua_isyieldable(L)) {
                    // A hook yield cannot be caught by pcall, unlike luaL_error.
                    lua_sethook(L, nullptr, 0, 0);
                    lua_yield(L, 0);
                }
                luaL_error(L, "Script instruction quota exceeded (%d ops)", instrLimit);
            }
        } else if (activeTopInstr_) {
            *activeTopInstr_ += 1000;
            if (*activeTopInstr_ > config_.maxInstructionsPerResume) {
                if (lua_isyieldable(L)) {
                    lua_sethook(L, nullptr, 0, 0);
                    lua_yield(L, 0);
                }
                luaL_error(L, "Script init instruction quota exceeded (%d ops)", config_.maxInstructionsPerResume);
            }
        }
        return;
    }

    if (event == LUA_HOOKLINE) {
        auto it = threadToSeq_.find(L);
        if (it == threadToSeq_.end()) return; // Only non-blocking pause inside coroutines!
        if (auto sc = coroutines_.find(it->second); sc != coroutines_.end() && sc->second.sync) {
            return; // AI handlers run synchronously inside the tick and can never be paused
        }

        lua_Debug ar{};
        if (!lua_getstack(L, 0, &ar) || !lua_getinfo(L, "Sl", &ar)) return;
        std::string src = NormalizeSourceName(ar.source);

        // Avoid re-breaking on the exact same line we just resumed from
        if (it->second == lastPausedSeqId_ && line == lastPausedLine_ && src == lastPausedFile_) {
            lastPausedLine_ = -1;
            return;
        }
        lastPausedLine_ = -1;

        bool shouldBreak = false;
        if (auto fit = breakpoints_.find(src); fit != breakpoints_.end()) {
            if (auto lit = fit->second.find(line); lit != fit->second.end() && lit->second.enabled) {
                bool condOk = lit->second.condition.empty() || evaluateConditionOnThread(L, lit->second.condition);
                if (condOk) {
                    ++lit->second.hitCount;
                    shouldBreak = true;
                }
            }
        }
        if (!shouldBreak && pauseNextLine_) {
            pauseNextLine_ = false;
            shouldBreak = true;
        }
        if (!shouldBreak && stepMode_ != DebugStepMode::None && it->second == stepOwnerSeq_) {
            int depth = GetCallStackDepth(L);
            if (stepMode_ == DebugStepMode::StepInto) {
                shouldBreak = true;
            } else if (stepMode_ == DebugStepMode::StepOver && depth <= stepTargetDepth_) {
                shouldBreak = true;
            } else if (stepMode_ == DebugStepMode::StepOut && depth < stepTargetDepth_) {
                shouldBreak = true;
            }
        }

        if (shouldBreak) {
            auto cit = coroutines_.find(it->second);
            if (cit == coroutines_.end()) return;
            // Yielding from a hook is only legal when the coroutine is yieldable (not inside a
            // C callback such as table.sort's comparator). Defer the pause to the next line.
            if (!lua_isyieldable(L)) {
                pauseNextLine_ = true;
                return;
            }
            auto& rec = cit->second;
            rec.pausedOnDebug = true;
            debugState_ = DebugRunState::Paused;
            stepMode_ = DebugStepMode::None;
            stepOwnerSeq_ = 0;
            pausedSeqId_ = rec.seqId;
            lastPausedSeqId_ = rec.seqId;
            lastPausedFile_ = src;
            lastPausedLine_ = line;
            capturePauseInfo(L, src, line);
            // Non-blocking yield right out of LUA_HOOKLINE (supported in Lua 5.4!)
            lua_yield(L, 0);
        }
    }
}

void LuaSandboxVM::capturePauseInfo(lua_State* thread, const std::string& src, int32_t line) {
    DebugPauseInfo info;
    info.sourceFile = src;
    info.luaLine = line;
    if (auto mapped = sourceMap_.findByLuaLine(src, line)) {
        info.triggerId = mapped->triggerId;
        info.astNodeId = mapped->astNodeId;
    }
    if (const auto* ctx = currentContextFor(thread)) {
        info.eventCtx = *ctx;
    }

    // Call stack
    lua_Debug ar{};
    for (int level = 0; lua_getstack(thread, level, &ar); ++level) {
        lua_getinfo(thread, "nSl", &ar);
        DebugStackFrame frame;
        frame.source = NormalizeSourceName(ar.source);
        frame.functionName = ar.name ? ar.name : "<anonymous>";
        frame.line = ar.currentline;
        info.callStack.push_back(std::move(frame));
    }

    // Local variables in top frame
    if (lua_getstack(thread, 0, &ar)) {
        for (int idx = 1;; ++idx) {
            const char* name = lua_getlocal(thread, &ar, idx);
            if (!name) break;
            if (name[0] != '(') { // skip internal temporaries
                DebugLocalVar lv;
                lv.name = name;
                lv.type = lua_typename(thread, lua_type(thread, -1));
                lv.value = DescribeLuaValue(thread, -1);
                info.locals.push_back(std::move(lv));
            }
            lua_pop(thread, 1);
        }
    }

    pauseInfo_ = std::move(info);
}

void LuaSandboxVM::addBreakpoint(const std::string& sourceFile, int32_t line) {
    addConditionalBreakpoint(sourceFile, line, "");
}

void LuaSandboxVM::addConditionalBreakpoint(const std::string& sourceFile, int32_t line, std::string condition) {
    auto& lineMap = breakpoints_[sourceFile];
    auto existing = lineMap.find(line);
    const bool wasEnabled = (existing != lineMap.end() && existing->second.enabled);
    DebugBreakpoint bp;
    bp.sourceFile = sourceFile;
    bp.line = line;
    bp.condition = std::move(condition);
    bp.enabled = true;
    lineMap[line] = std::move(bp);
    if (!wasEnabled) ++enabledBreakpointCount_;
}

void LuaSandboxVM::setBreakpointEnabled(const std::string& sourceFile, int32_t line, bool enabled) {
    if (auto it = breakpoints_.find(sourceFile); it != breakpoints_.end()) {
        if (auto lit = it->second.find(line); lit != it->second.end()) {
            if (lit->second.enabled != enabled) {
                lit->second.enabled = enabled;
                if (enabled) ++enabledBreakpointCount_;
                else if (enabledBreakpointCount_ > 0) --enabledBreakpointCount_;
            }
        }
    }
}

void LuaSandboxVM::removeBreakpoint(const std::string& sourceFile, int32_t line) {
    if (auto it = breakpoints_.find(sourceFile); it != breakpoints_.end()) {
        if (auto lit = it->second.find(line); lit != it->second.end()) {
            if (lit->second.enabled && enabledBreakpointCount_ > 0) --enabledBreakpointCount_;
            it->second.erase(lit);
        }
        if (it->second.empty()) breakpoints_.erase(it);
    }
}

void LuaSandboxVM::clearBreakpoints() {
    breakpoints_.clear();
    enabledBreakpointCount_ = 0;
}

bool LuaSandboxVM::hasBreakpoint(const std::string& sourceFile, int32_t line) const {
    if (auto it = breakpoints_.find(sourceFile); it != breakpoints_.end()) {
        if (auto lit = it->second.find(line); lit != it->second.end()) {
            return lit->second.enabled;
        }
    }
    return false;
}

std::vector<DebugBreakpoint> LuaSandboxVM::listBreakpoints() const {
    std::vector<DebugBreakpoint> out;
    for (const auto& [file, lineMap] : breakpoints_) {
        for (const auto& [line, bp] : lineMap) {
            out.push_back(bp);
        }
    }
    std::sort(out.begin(), out.end(), [](const DebugBreakpoint& a, const DebugBreakpoint& b) {
        if (a.sourceFile != b.sourceFile) return a.sourceFile < b.sourceFile;
        return a.line < b.line;
    });
    return out;
}

void LuaSandboxVM::addAstBreakpoint(const std::string& triggerId, uint32_t astNodeId) {
    if (auto mapped = sourceMap_.findByAstNode(triggerId, astNodeId)) {
        addBreakpoint(mapped->luaFile, mapped->luaLine);
    }
}

void LuaSandboxVM::removeAstBreakpoint(const std::string& triggerId, uint32_t astNodeId) {
    if (auto mapped = sourceMap_.findByAstNode(triggerId, astNodeId)) {
        removeBreakpoint(mapped->luaFile, mapped->luaLine);
    }
}

void LuaSandboxVM::debuggerPause() {
    if (debugState_ == DebugRunState::Running) {
        pauseNextLine_ = true;
    }
}

bool LuaSandboxVM::evaluateConditionOnThread(lua_State* thread, const std::string& cond) {
    if (cond.empty() || !L_ || !thread) return true;
    auto res = evaluateInContext(L_, thread, 0, cond, true);
    if (!res.ok) return false;
    return res.value != "false" && res.value != "nil";
}

DebugEvalResult LuaSandboxVM::evaluateInContext(lua_State* evalState, lua_State* targetThread,
                                                int32_t frameLevel, std::string_view code, bool preferReturn) {
    DebugEvalResult out;
    if (!evalState) {
        out.error = "Lua VM not initialized";
        return out;
    }
    int baseTop = lua_gettop(evalState);

    std::string chunk;
    int loadStatus = LUA_ERRSYNTAX;
    if (preferReturn) {
        chunk = "return " + std::string(code);
        loadStatus = luaL_loadbufferx(evalState, chunk.data(), chunk.size(), "=(watch)", "t");
    }
    if (loadStatus != LUA_OK) {
        if (preferReturn) lua_pop(evalState, 1);
        chunk = std::string(code);
        loadStatus = luaL_loadbufferx(evalState, chunk.data(), chunk.size(), "=(repl)", "t");
        if (loadStatus != LUA_OK) {
            out.error = lua_tostring(evalState, -1) ? lua_tostring(evalState, -1) : "syntax error";
            lua_settop(evalState, baseTop);
            return out;
        }
    }

    // Build sandboxed _ENV table capturing paused coroutine frame locals + upvalues, falling back to _G
    lua_newtable(evalState); // env
    if (targetThread) {
        lua_Debug ar{};
        if (lua_getstack(targetThread, frameLevel, &ar)) {
            // Upvalues of active function
            if (lua_getinfo(targetThread, "f", &ar)) {
                for (int u = 1;; ++u) {
                    const char* uname = lua_getupvalue(targetThread, -1, u);
                    if (!uname) break;
                    if (std::string_view(uname) != "_ENV") {
                        lua_xmove(targetThread, evalState, 1);
                        lua_setfield(evalState, -2, uname);
                    } else {
                        lua_pop(targetThread, 1);
                    }
                }
                lua_pop(targetThread, 1); // pop function
            }
            // Locals shadow upvalues
            for (int idx = 1;; ++idx) {
                const char* lname = lua_getlocal(targetThread, &ar, idx);
                if (!lname) break;
                if (lname[0] != '(') {
                    lua_xmove(targetThread, evalState, 1);
                    lua_setfield(evalState, -2, lname);
                } else {
                    lua_pop(targetThread, 1);
                }
            }
        }
    }
    // Metatable __index -> _G and __newindex -> _G so REPL mutations persist
    lua_newtable(evalState);
    lua_pushglobaltable(evalState);
    lua_setfield(evalState, -2, "__index");
    lua_pushglobaltable(evalState);
    lua_setfield(evalState, -2, "__newindex");
    lua_setmetatable(evalState, -2);
    lua_setupvalue(evalState, -2, 1); // set _ENV on loaded chunk

    // Protect eval from infinite loops
    int32_t evalInstr = 0;
    int32_t* prevTopInstr = activeTopInstr_;
    activeTopInstr_ = &evalInstr;
    lua_Hook prevHook = lua_gethook(evalState);
    int prevMask = lua_gethookmask(evalState);
    int prevCount = lua_gethookcount(evalState);
    lua_sethook(evalState, &LuaSandboxVM::LuaDebugHook, LUA_MASKCOUNT, 1000);

    int callStatus = lua_pcall(evalState, 0, 1, 0);

    lua_sethook(evalState, prevHook, prevMask, prevCount);
    activeTopInstr_ = prevTopInstr;

    if (callStatus != LUA_OK) {
        out.error = lua_tostring(evalState, -1) ? lua_tostring(evalState, -1) : "runtime error";
        lua_settop(evalState, baseTop);
        return out;
    }

    out.ok = true;
    out.type = lua_typename(evalState, lua_type(evalState, -1));
    out.value = DescribeLuaValue(evalState, -1);
    lua_settop(evalState, baseTop);
    return out;
}

DebugEvalResult LuaSandboxVM::evalWatchExpression(std::string_view expr, int32_t frameLevel) {
    lua_State* targetThread = nullptr;
    if (debugState_ == DebugRunState::Paused && pausedSeqId_ != 0) {
        if (auto it = coroutines_.find(pausedSeqId_); it != coroutines_.end()) {
            targetThread = it->second.thread;
        }
    }
    return evaluateInContext(L_, targetThread, frameLevel, expr, true);
}

DebugEvalResult LuaSandboxVM::executeDebugCommand(std::string_view code) {
    lua_State* targetThread = nullptr;
    if (debugState_ == DebugRunState::Paused && pausedSeqId_ != 0) {
        if (auto it = coroutines_.find(pausedSeqId_); it != coroutines_.end()) {
            targetThread = it->second.thread;
        }
    }
    return evaluateInContext(L_, targetThread, 0, code, true);
}

void LuaSandboxVM::debuggerContinue() {
    if (debugState_ != DebugRunState::Paused) return;
    uint64_t seq = pausedSeqId_;
    debugState_ = DebugRunState::Running;
    stepMode_ = DebugStepMode::None;
    pauseInfo_.reset();
    pausedSeqId_ = 0;
    readyQueue_.push_front(seq);
}

void LuaSandboxVM::debuggerStepInto() {
    if (debugState_ != DebugRunState::Paused) return;
    uint64_t seq = pausedSeqId_;
    debugState_ = DebugRunState::Running;
    stepMode_ = DebugStepMode::StepInto;
    stepOwnerSeq_ = seq;
    pauseInfo_.reset();
    pausedSeqId_ = 0;
    readyQueue_.push_front(seq);
}

void LuaSandboxVM::debuggerStepOver() {
    if (debugState_ != DebugRunState::Paused) return;
    uint64_t seq = pausedSeqId_;
    if (auto it = coroutines_.find(seq); it != coroutines_.end()) {
        stepTargetDepth_ = GetCallStackDepth(it->second.thread);
    }
    debugState_ = DebugRunState::Running;
    stepMode_ = DebugStepMode::StepOver;
    stepOwnerSeq_ = seq;
    pauseInfo_.reset();
    pausedSeqId_ = 0;
    readyQueue_.push_front(seq);
}

void LuaSandboxVM::debuggerStepOut() {
    if (debugState_ != DebugRunState::Paused) return;
    uint64_t seq = pausedSeqId_;
    if (auto it = coroutines_.find(seq); it != coroutines_.end()) {
        stepTargetDepth_ = GetCallStackDepth(it->second.thread);
    }
    debugState_ = DebugRunState::Running;
    stepMode_ = DebugStepMode::StepOut;
    stepOwnerSeq_ = seq;
    pauseInfo_.reset();
    pausedSeqId_ = 0;
    readyQueue_.push_front(seq);
}

void LuaSandboxVM::recordError(lua_State* L, std::string msg) {
    ScriptErrorEvent ev;
    ev.message = msg;
    lua_Debug ar{};
    if (L && lua_getstack(L, 0, &ar) && lua_getinfo(L, "Sl", &ar)) {
        ev.source = NormalizeSourceName(ar.source);
        ev.line = ar.currentline;
        if (auto mapped = sourceMap_.findByLuaLine(ev.source, ev.line)) {
            ev.triggerId = mapped->triggerId;
            ev.astNodeId = mapped->astNodeId;
        }
    }
    Logger::Instance().error("LuaVM", "{}:{} - {}", ev.source, ev.line, ev.message);
    errors_.push_back(std::move(ev));
}

} // namespace wce
