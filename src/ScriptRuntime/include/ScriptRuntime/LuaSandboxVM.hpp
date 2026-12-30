#pragma once

#include "CoreBase/EntityHandle.hpp"
#include "ScriptRuntime/EcaAst.hpp"
#include "ScriptRuntime/SimHostBridge.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <queue>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct lua_State;
struct lua_Debug;

namespace wce {

struct SandboxConfig {
    std::size_t maxMemoryBytes = 16 * 1024 * 1024; // 16 MB hard memory cap
    int32_t maxInstructionsPerResume = 200000;     // Circuit breaker for infinite loops
    int32_t maxEventRecursionDepth = 32;
    bool operator==(const SandboxConfig&) const noexcept = default;
};

enum class DebugRunState : uint8_t {
    Running = 0,
    Paused
};

enum class DebugStepMode : uint8_t {
    None = 0,
    StepInto,
    StepOver,
    StepOut
};

struct DebugLocalVar {
    std::string name;
    std::string type;
    std::string value;
};

struct DebugStackFrame {
    std::string source;
    std::string functionName;
    int32_t line = 0;
};

struct DebugPauseInfo {
    std::string sourceFile;
    int32_t luaLine = 0;
    std::string triggerId;
    uint32_t astNodeId = 0;
    EventContext eventCtx;
    std::vector<DebugStackFrame> callStack;
    std::vector<DebugLocalVar> locals;
};

struct DebugBreakpoint {
    std::string sourceFile;
    int32_t line = 1;
    std::string condition;
    bool enabled = true;
    uint32_t hitCount = 0;
};

struct DebugEvalResult {
    bool ok = false;
    std::string type;
    std::string value;
    std::string error;
};

struct ScriptErrorEvent {
    std::string message;
    std::string source;
    int32_t line = 0;
    std::string triggerId;
    uint32_t astNodeId = 0;
};

struct PeriodicRegistration {
    int luaFuncRef = -1;
    uint64_t intervalTicks = 30;
    uint64_t nextFireTick = 30;
    std::string chunk;
};

class LuaSandboxVM {
public:
    LuaSandboxVM();
    ~LuaSandboxVM();

    LuaSandboxVM(const LuaSandboxVM&) = delete;
    LuaSandboxVM& operator=(const LuaSandboxVM&) = delete;

    bool initialize(ISimHost* host, const SandboxConfig& cfg = {});
    void shutdown();

    // Load & execute Lua text chunk or precompiled bytecode
    bool executeScript(std::string_view source, std::string_view chunkName = "script.lua", std::string* outError = nullptr);
    bool executeBytecode(std::span<const uint8_t> bytecode, std::string_view chunkName = "script.luac", std::string* outError = nullptr);
    static bool CompileToBytecode(std::string_view source, std::string_view chunkName,
                                  std::vector<uint8_t>& outBytecode, std::string* outError = nullptr);
    static bool CheckSyntax(std::string_view source, std::string_view chunkName,
                            int32_t* outErrorLine = nullptr, std::string* outError = nullptr);

    void setSourceMap(SourceMap map) { sourceMap_ = std::move(map); }
    const SourceMap& sourceMap() const noexcept { return sourceMap_; }
    const SandboxConfig& config() const noexcept { return config_; }

    // Event dispatch (each listener spawns an isolated coroutine with its own EventContext snapshot!)
    void dispatchEvent(std::string_view eventName, const EventContext& ctx);
    void dispatchRegionEvent(std::string_view eventName, std::string_view regionId, const EventContext& ctx);
    void dispatchAbilityEvent(std::string_view abilityId, const EventContext& ctx);

    // ---- AI takeover (Engine.RegisterAI) ----
    // True when at least one AI handler is registered (cheap gate for the per-unit hot path).
    bool hasAIHandlers() const noexcept { return aiHandlerCount_ > 0; }
    // Synchronously runs the AI handlers matching `unit` in priority order: explicit aiScript tag,
    // exact prototype id, then each entry of `categories` ("monster"/"boss"/"hero"/"companion"), then "*".
    // Returns true as soon as one handler returns true (= it took over; built-in AI must be skipped).
    // Handlers run with a reduced instruction budget, cannot Wait(), and are disabled after repeated faults.
    bool invokeAIHandlers(std::string_view aiScript, std::string_view protoId,
                          std::span<const std::string_view> categories,
                          EntityHandle unit, int32_t owner);

    // Advances periodic timers and wakes suspended Wait() coroutines for currentTick.
    // Returns false if VM paused on a breakpoint (SimCore should pause advancing ticks!).
    bool tickScheduler(uint64_t currentTick);

    // ---- Non-blocking Breakpoint Debugger API ----
    void addBreakpoint(const std::string& sourceFile, int32_t line);
    void addConditionalBreakpoint(const std::string& sourceFile, int32_t line, std::string condition);
    void setBreakpointEnabled(const std::string& sourceFile, int32_t line, bool enabled);
    void removeBreakpoint(const std::string& sourceFile, int32_t line);
    void clearBreakpoints();
    bool hasBreakpoint(const std::string& sourceFile, int32_t line) const;
    std::vector<DebugBreakpoint> listBreakpoints() const;
    void addAstBreakpoint(const std::string& triggerId, uint32_t astNodeId);
    void removeAstBreakpoint(const std::string& triggerId, uint32_t astNodeId);

    DebugRunState debugState() const noexcept { return debugState_; }
    bool isPaused() const noexcept { return debugState_ == DebugRunState::Paused; }
    const std::optional<DebugPauseInfo>& pauseInfo() const noexcept { return pauseInfo_; }

    void debuggerPause();
    void debuggerContinue();
    void debuggerStepInto();
    void debuggerStepOver();
    void debuggerStepOut();

    // Watch expression & live Debug REPL console evaluation
    DebugEvalResult evalWatchExpression(std::string_view expr, int32_t frameLevel = 0);
    DebugEvalResult executeDebugCommand(std::string_view code);

    // Telemetry & diagnostics
    std::size_t memoryUsedBytes() const noexcept { return memUsedBytes_; }
    std::size_t memoryLimitBytes() const noexcept { return config_.maxMemoryBytes; }
    std::size_t activeCoroutineCount() const noexcept { return coroutines_.size(); }
    const std::vector<ScriptErrorEvent>& errors() const noexcept { return errors_; }
    void clearErrors() { errors_.clear(); }

    // Internal callbacks used by C hooks & Lua API bindings
    void onHook(lua_State* L, int event, int line);
    int onLuaWait(lua_State* L);
    int onRegisterEvent(lua_State* L, std::string_view eventName, std::string_view filterKey);
    int onRegisterPeriodic(lua_State* L);
    const EventContext* currentContextFor(lua_State* L) const;
    ISimHost* host() const noexcept { return host_; }

private:
    struct CoroutineRecord {
        uint64_t seqId = 0;
        lua_State* thread = nullptr;
        int registryRef = -1;
        EventContext ctx;
        uint64_t wakeTick = 0;
        bool waiting = false;
        bool pausedOnDebug = false;
        int32_t instrCount = 0;
        bool quotaExceeded = false; // sticky: coroutine is killed on the next resume
        bool sync = false;          // synchronous AI-handler call: no Wait(), no debugger line pauses
        int32_t instrLimit = 0;     // 0 = SandboxConfig::maxInstructionsPerResume
        int32_t depth = 0;          // RunTrigger nesting depth
        std::string chunk;          // source chunk that spawned this coroutine (for registration ownership)
    };

    struct WakeEntry {
        uint64_t wakeTick = 0;
        uint64_t seqId = 0;
        bool operator>(const WakeEntry& o) const noexcept {
            return wakeTick > o.wakeTick || (wakeTick == o.wakeTick && seqId > o.seqId);
        }
    };

    static void* SandboxAlloc(void* ud, void* ptr, std::size_t osize, std::size_t nsize);
    static void LuaDebugHook(lua_State* L, ::lua_Debug* ar);

    void registerEngineBindings();
    void recountAIHandlers();
    bool runAIListener(int funcRef, const std::string& chunk, const EventContext& ctx,
                       EntityHandle unit, std::string_view kind);
    void spawnCoroutine(int funcRef, const EventContext& ctx, int32_t depth = 0, std::string_view chunk = {});
    std::string currentChunkFor(lua_State* L) const;
    void resumeCoroutine(uint64_t seqId);
    void destroyCoroutine(uint64_t seqId);
    bool runTopLevelChunk(std::string* outError);
    void purgeChunkRegistrations(const std::string& chunk);
    void updateHooksFor(lua_State* thread);
    void capturePauseInfo(lua_State* thread, const std::string& src, int32_t line);
    void recordError(lua_State* L, std::string msg);
    static int GetCallStackDepth(lua_State* L);

    lua_State* L_ = nullptr;
    ISimHost* host_ = nullptr;
    SandboxConfig config_;
    std::size_t memUsedBytes_ = 0;

    SourceMap sourceMap_;
    std::vector<ScriptErrorEvent> errors_;

    // Event listeners keyed by "EventName" or "EventName:FilterKey"
    struct ListenerEntry {
        int funcRef = -1;
        std::string chunk;
    };
    std::unordered_map<std::string, std::vector<ListenerEntry>> listeners_;
    std::vector<PeriodicRegistration> periodics_;
    std::size_t aiHandlerCount_ = 0;                 // registered "AIThink:*" listeners
    std::unordered_map<int, int32_t> aiFaults_;      // funcRef -> consecutive faults (disabled at the limit)
    std::string activeChunk_;

    // Active coroutines & deterministic min-heap wake queue
    uint64_t nextSeqId_ = 1;
    std::unordered_map<uint64_t, CoroutineRecord> coroutines_;
    std::unordered_map<lua_State*, uint64_t> threadToSeq_;
    std::priority_queue<WakeEntry, std::vector<WakeEntry>, std::greater<WakeEntry>> wakeQueue_;
    std::deque<uint64_t> readyQueue_;

    // Reusable persistent coroutine for synchronous AI handlers (avoids lua_newthread/luaL_ref churn)
    lua_State* aiThread_ = nullptr;
    int aiThreadRef_ = -2; // LUA_NOREF
    bool aiThreadBusy_ = false;
    int32_t* activeTopInstr_ = nullptr;

    // Debugger state
    std::unordered_map<std::string, std::unordered_map<int32_t, DebugBreakpoint>> breakpoints_;
    std::size_t enabledBreakpointCount_ = 0;
    DebugRunState debugState_ = DebugRunState::Running;
    DebugStepMode stepMode_ = DebugStepMode::None;
    bool pauseNextLine_ = false;
    int32_t stepTargetDepth_ = 0;
    uint64_t stepOwnerSeq_ = 0; // stepMode_ only applies to this coroutine
    uint64_t pausedSeqId_ = 0;
    uint64_t lastPausedSeqId_ = 0;
    std::string lastPausedFile_;
    int32_t lastPausedLine_ = -1;
    std::optional<DebugPauseInfo> pauseInfo_;

    bool evaluateConditionOnThread(lua_State* thread, const std::string& cond);
    DebugEvalResult evaluateInContext(lua_State* evalState, lua_State* targetThread,
                                      int32_t frameLevel, std::string_view code, bool preferReturn);
};

} // namespace wce
