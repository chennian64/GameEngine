#pragma once

// Documentation + ready-to-use templates for the map-script AI API (Engine.RegisterAI & friends).
// Shared by the World Editor (template buttons / API reference) and the tests, which verify that every
// documented function really exists in the Lua sandbox so the docs can never drift from the bindings.

namespace wce {

struct AiApiDoc {
    const char* name;        // Engine.<name>
    const char* signature;   // human readable signature
    const char* description; // one-line description (Chinese, shown in the editor)
};

inline constexpr AiApiDoc kAiApiDocs[] = {
    // ---- takeover hook ----
    {"RegisterAI", "Engine.RegisterAI([scope,] fn(unit, kind) -> bool)",
     "注册 AI 接管回调。scope=自定义ai_script标签/原型ID/\"monster\"/\"boss\"/\"hero\"/\"companion\"/\"*\"(默认)；返回 true 接管本次决策，false/nil 交还引擎默认 AI"},
    {"SetUnitAIScript", "Engine.SetUnitAIScript(unit, scriptTag) -> bool",
     "给单位动态绑定自定义 AI 脚本标签（最高优先匹配 Engine.RegisterAI(scriptTag, fn)；传空串解除）"},
    {"GetUnitAIScript", "Engine.GetUnitAIScript(unit) -> string", "读取单位当前绑定的自定义 AI 脚本标签"},
    // ---- AI parameters ----
    {"SetAIProfile", "Engine.SetAIProfile(unit, profile) -> bool",
     "切换 AI 档案: lane_attacker / guard_leash / boss_caster / skirmisher_flee / static_turret / player_controlled"},
    {"GetAIProfile", "Engine.GetAIProfile(unit) -> string", "读取 AI 档案名"},
    {"SetAIState", "Engine.SetAIState(unit, state) -> bool", "强制 AI 状态: Idle/Patrol/Chase/Combat/Flee/ReturnLeash"},
    {"GetUnitAIState", "Engine.GetUnitAIState(unit) -> string", "读取当前 AI 状态"},
    {"SetAIHome", "Engine.SetAIHome(unit, x, y) -> bool", "设置回巢点（脱战/逃跑回归位置）"},
    {"GetAIHomeX", "Engine.GetAIHomeX(unit) -> number", "回巢点 X"},
    {"GetAIHomeY", "Engine.GetAIHomeY(unit) -> number", "回巢点 Y"},
    {"SetAILeashRange", "Engine.SetAILeashRange(unit, range) -> bool", "设置拉脱距离（离巢点超过则脱战回巢）"},
    {"GetAILeashRange", "Engine.GetAILeashRange(unit) -> number", "读取拉脱距离"},
    {"SetAIFleeHpRatio", "Engine.SetAIFleeHpRatio(unit, ratio) -> bool", "残血逃跑阈值 0~1（0 = 不逃跑）"},
    {"SetAIPatrol", "Engine.SetAIPatrol(unit, {x1,y1,x2,y2,...}|{{x,y},...}|nil) -> bool", "设置巡逻路线（nil 清除）"},
    {"SetAIEnraged", "Engine.SetAIEnraged(unit, [on]) -> bool", "设置狂暴标记"},
    {"IsAIEnraged", "Engine.IsAIEnraged(unit) -> bool", "是否已狂暴"},
    // ---- threat & targeting ----
    {"AddThreat", "Engine.AddThreat(unit, attacker, amount)", "给 unit 的仇恨表增加 attacker 的仇恨"},
    {"ClearThreat", "Engine.ClearThreat(unit)", "清空仇恨表"},
    {"GetThreat", "Engine.GetThreat(unit, attacker) -> number", "读取 attacker 在 unit 仇恨表中的数值"},
    {"GetThreatTarget", "Engine.GetThreatTarget(unit) -> unit|0", "当前仇恨目标（无则 0）"},
    {"GetUnitTarget", "Engine.GetUnitTarget(unit) -> unit|0", "当前攻击目标（无则 0）"},
    {"SetUnitTarget", "Engine.SetUnitTarget(unit, target) -> bool", "设置当前攻击目标（0 清除）"},
    {"GetUnitAttackRange", "Engine.GetUnitAttackRange(unit) -> number", "攻击距离"},
    {"GetUnitAcquireRange", "Engine.GetUnitAcquireRange(unit) -> number", "索敌距离"},
    {"FindNearestEnemy", "Engine.FindNearestEnemy(unit, radius) -> unit|0", "半径内最近的可见敌人（无则 0）"},
    {"GetEnemiesInRange", "Engine.GetEnemiesInRange(unit, radius) -> {unit,...}", "半径内全部可见敌人，按距离从近到远"},
    // ---- status & abilities ----
    {"IsUnitStunned", "Engine.IsUnitStunned(unit) -> bool", "是否被眩晕"},
    {"IsUnitSilenced", "Engine.IsUnitSilenced(unit) -> bool", "是否被沉默"},
    {"IsUnitCasting", "Engine.IsUnitCasting(unit) -> bool", "是否正在引导/施法"},
    {"GetUnitAbilityCount", "Engine.GetUnitAbilityCount(unit) -> int", "技能栏数量"},
    {"GetUnitAbilityId", "Engine.GetUnitAbilityId(unit, slot) -> string", "第 slot 个技能的原型 ID（slot 从 0 开始）"},
    {"GetUnitAbilityCooldown", "Engine.GetUnitAbilityCooldown(unit, slot) -> number", "技能剩余冷却（秒）"},
    {"IsAbilityReady", "Engine.IsAbilityReady(unit, slot) -> bool", "技能是否可释放（冷却/控制/资源/公共冷却）"},
    {"CastAbilitySlotOnUnit", "Engine.CastAbilitySlotOnUnit(unit, slot, target) -> bool", "对目标单位释放技能栏技能"},
    {"CastAbilitySlot", "Engine.CastAbilitySlot(unit, slot, x, y) -> bool", "对地点释放技能栏技能"},
    {"GetUnitOrder", "Engine.GetUnitOrder(unit) -> string", "当前命令: Idle/Move/AttackMove/AttackUnit/Patrol/..."},
    // ---- orders (pre-existing, used constantly in AI) ----
    {"OrderMoveTo", "Engine.OrderMoveTo(unit, x, y)", "移动"},
    {"OrderAttackMoveTo", "Engine.OrderAttackMoveTo(unit, x, y)", "攻击移动"},
    {"OrderAttackUnit", "Engine.OrderAttackUnit(unit, target)", "锁定攻击目标"},
    {"StopUnit", "Engine.StopUnit(unit)", "停止"},
    // ---- built-in behaviour as building blocks ----
    {"AutoCastAbilities", "Engine.AutoCastAbilities(unit, target) -> bool", "调用引擎内置的智能技能选择（怪物/Boss/英雄通用）"},
    {"HeroAutoManage", "Engine.HeroAutoManage(hero) -> bool", "英雄内置杂务：自动加点、换装、用物品"},
    {"SetHeroAutoAI", "Engine.SetHeroAutoAI(player, [on])", "开关玩家英雄自动托管（\"hero\" 脚本仅在托管开启时生效）"},
    {"IsHeroAutoAI", "Engine.IsHeroAutoAI(player) -> bool", "玩家英雄是否处于自动托管"},
};

struct AiScriptTemplate {
    const char* title;
    const char* source;
};

inline constexpr AiScriptTemplate kAiScriptTemplates[] = {
    {"怪物 AI：残血逃跑 + 其余走默认",
     R"LUA(-- 所有野怪(scope="monster")：生命低于 25% 时逃回巢点，其余情况沿用引擎默认 AI
Engine.RegisterAI("monster", function(unit, kind)
    local hp = Engine.GetUnitHP(unit) / math.max(1, Engine.GetUnitMaxHP(unit))
    if hp < 0.25 then
        Engine.SetAIState(unit, "Flee")
        Engine.OrderMoveTo(unit, Engine.GetAIHomeX(unit), Engine.GetAIHomeY(unit))
        return true   -- 接管：本次不再执行默认 AI
    end
    return false      -- 交还默认 AI
end)
)LUA"},
    {"BOSS AI：阶段狂暴 + 按需放技能",
     R"LUA(-- 指定原型的 Boss（把 "unit.boss.xxx" 换成你的 Boss 原型 ID；也可用 "boss" 匹配全部 Boss）
Engine.RegisterAI("boss", function(boss, kind)
    local foe = Engine.FindNearestEnemy(boss, 18)
    if foe == 0 then return false end        -- 没有敌人：默认 AI 负责待机/回巢

    local hp = Engine.GetUnitHP(boss) / math.max(1, Engine.GetUnitMaxHP(boss))
    if hp < 0.5 and not Engine.IsAIEnraged(boss) then
        Engine.SetAIEnraged(boss, true)
        Engine.AddBuff(boss, "buff.base.war_drums", 12.0)
        Engine.ShowFloatingText("Boss 狂暴!", Engine.GetUnitX(boss), Engine.GetUnitY(boss))
    end

    Engine.SetUnitTarget(boss, foe)
    -- 狂暴后优先放第 2 个技能(槽位从 0 开始)，否则交给内置智能选技
    if Engine.IsAIEnraged(boss) and Engine.IsAbilityReady(boss, 1) then
        Engine.CastAbilitySlotOnUnit(boss, 1, foe)
        return true
    end
    return false
end)
)LUA"},
    {"英雄 AI：自动托管下的自定义战斗",
     R"LUA(-- 玩家英雄在“自动托管”开启时的战斗逻辑：周围有敌人就打，没有敌人交给默认 AI 去刷怪/进副本
Engine.RegisterAI("hero", function(hero, kind)
    Engine.HeroAutoManage(hero)                      -- 内置杂务：加点/换装/用药
    local foe = Engine.FindNearestEnemy(hero, 14)
    if foe == 0 then return false end

    Engine.AutoCastAbilities(hero, foe)               -- 内置智能放技能
    if Engine.GetUnitOrder(hero) ~= "AttackUnit" then
        Engine.OrderAttackUnit(hero, foe)             -- 锁定攻击
    end
    return true
end)
)LUA"},
    {"队友 AI：队友英雄专用逻辑",
     R"LUA(-- 队友英雄(scope="companion")：血量低于 30% 时后撤，其余沿用默认队友 AI
Engine.RegisterAI("companion", function(unit, kind)
    local hp = Engine.GetUnitHP(unit) / math.max(1, Engine.GetUnitMaxHP(unit))
    if hp < 0.3 then
        local foe = Engine.FindNearestEnemy(unit, 10)
        if foe ~= 0 then
            local dx = Engine.GetUnitX(unit) - Engine.GetUnitX(foe)
            local dy = Engine.GetUnitY(unit) - Engine.GetUnitY(foe)
            Engine.OrderMoveTo(unit, Engine.GetUnitX(unit) + dx, Engine.GetUnitY(unit) + dy)
            return true
        end
    end
    return false
end)
)LUA"},
};

} // namespace wce
