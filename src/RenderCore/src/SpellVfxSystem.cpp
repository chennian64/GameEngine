#include "RenderCore/SpellVfxSystem.hpp"

#include <algorithm>
#include <cmath>

namespace wce {
namespace {

void addRingBurst(std::vector<VfxShockRing>& rings, Vec3 pos, float startR, float endR, Color4 col, float life) {
    rings.push_back({pos, startR, endR, col, 0.0f, life});
}

void addBeamPillar(std::vector<VfxBeam>& beams, Vec3 pos, float startR, float endR, float h, Color4 col, float life) {
    beams.push_back({pos, startR, endR, h, col, 0.0f, life});
}

void addRadialParticles(SpellVfxSystem& /*sys*/, std::vector<VfxParticle>& particles, uint32_t& seed,
                        Vec3 origin, int count, Color4 col, float speedMin, float speedMax,
                        float vyBase, float gravity, Vec3 startScale, Vec3 endScale,
                        float lifeMin, float lifeMax, float ringRadius = 0.25f, float spinSpeed = 6.0f,
                        bool isMeleeSpark = false) {
    auto rnd = [&seed]() -> float {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return static_cast<float>(seed & 0xFFFFu) / 65535.0f;
    };
    for (int i = 0; i < count; ++i) {
        float ang = (2.0f * kPi * i) / static_cast<float>(count) + rnd() * 0.4f;
        float r0 = ringRadius * (0.3f + 0.7f * rnd());
        float spd = speedMin + rnd() * (speedMax - speedMin);
        float life = lifeMin + rnd() * (lifeMax - lifeMin);
        particles.push_back({
            origin + Vec3{std::cos(ang) * r0, rnd() * 0.35f, std::sin(ang) * r0},
            {std::cos(ang) * spd, vyBase + rnd() * std::max(0.5f, vyBase * 0.4f), std::sin(ang) * spd},
            gravity, ang, spinSpeed + rnd() * 4.0f,
            startScale, endScale, col, 0.0f, life, isMeleeSpark
        });
    }
}

void addRisingColumnParticles(std::vector<VfxParticle>& particles, uint32_t& seed,
                              Vec3 origin, int count, float columnRadius, float height, Color4 col,
                              float vyMin, float vyMax, float lifeMin, float lifeMax, Vec3 startScale) {
    auto rnd = [&seed]() -> float {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return static_cast<float>(seed & 0xFFFFu) / 65535.0f;
    };
    for (int i = 0; i < count; ++i) {
        float ang = rnd() * 2.0f * kPi;
        float r = columnRadius * std::sqrt(rnd());
        float life = lifeMin + rnd() * (lifeMax - lifeMin);
        particles.push_back({
            origin + Vec3{std::cos(ang) * r, rnd() * 0.3f, std::sin(ang) * r},
            {std::cos(ang) * 0.35f, vyMin + rnd() * (vyMax - vyMin), std::sin(ang) * 0.35f},
            0.0f, ang, 4.0f + rnd() * 5.0f,
            startScale, startScale * 0.2f, col, 0.0f, life
        });
    }
}

} // namespace

float SpellVfxSystem::nextRand01() noexcept {
    seed_ ^= seed_ << 13;
    seed_ ^= seed_ >> 17;
    seed_ ^= seed_ << 5;
    return static_cast<float>(seed_ & 0xFFFFu) / 65535.0f;
}

void SpellVfxSystem::clear() {
    particles_.clear();
    beams_.clear();
    rings_.clear();
    slashArcs_.clear();
}

void SpellVfxSystem::spawnSlashArc(Vec3 origin, float yaw, float radius, Color4 color,
                                   bool isCrit, bool isHeavy, std::string_view style) {
    if (style == "slash_cross") {
        // Execution / Empowered Finisher: twin counter-tilted X-slash crescents (+ hot-white core on crit)
        const float r = std::clamp(radius, 1.25f, 3.6f);
        VfxSlashArc a1;
        a1.pos = origin;
        a1.yaw = yaw;
        a1.tiltZ = 0.42f;
        a1.sweepDir = 1.0f;
        a1.startAngle = -0.88f;
        a1.endAngle = 0.76f;
        a1.radius = r * 1.18f;
        a1.color = color;
        a1.age = 0.0f;
        a1.lifetime = 0.25f;
        a1.isCrit = isCrit;
        a1.isHeavy = true;
        slashArcs_.push_back(a1);

        VfxSlashArc a2 = a1;
        a2.pos.y += 0.05f;
        a2.tiltZ = -0.42f;
        a2.sweepDir = -1.0f;
        a2.radius = r * 1.12f;
        a2.lifetime = 0.23f;
        a2.color = {std::min(1.0f, color.r * 0.72f + 0.28f),
                    std::min(1.0f, color.g * 0.72f + 0.28f),
                    std::min(1.0f, color.b * 0.72f + 0.22f), 1.0f};
        slashArcs_.push_back(a2);

        if (isCrit) {
            VfxSlashArc core = a1;
            core.pos.y += 0.03f;
            core.tiltZ = 0.20f;
            core.radius = r * 0.88f;
            core.color = {1.0f, 0.98f, 0.88f, 1.0f};
            core.lifetime = 0.17f;
            slashArcs_.push_back(core);
        }
    } else if (style == "slash_spin") {
        // 360-degree Whirlwind / Bladestorm / Divine Storm / Fan of Knives twin opposing crescents
        const float r = std::clamp(radius, 1.45f, 4.0f);
        for (int k = 0; k < 2; ++k) {
            VfxSlashArc sp;
            sp.pos = origin + Vec3{0.0f, (k == 0) ? 0.0f : 0.08f, 0.0f};
            sp.yaw = yaw + (k == 0 ? 0.0f : kPi);
            sp.tiltZ = (k == 0) ? 0.09f : -0.09f;
            sp.sweepDir = 1.0f;
            sp.startAngle = -1.25f;
            sp.endAngle = 1.25f;
            sp.radius = r;
            sp.color = color;
            sp.age = 0.0f;
            sp.lifetime = 0.24f;
            sp.isCrit = isCrit;
            sp.isHeavy = true;
            slashArcs_.push_back(sp);
        }
        if (isCrit) {
            VfxSlashArc inner;
            inner.pos = origin + Vec3{0.0f, 0.04f, 0.0f};
            inner.yaw = yaw + kPi * 0.5f;
            inner.tiltZ = 0.04f;
            inner.sweepDir = 1.0f;
            inner.startAngle = -1.20f;
            inner.endAngle = 1.20f;
            inner.radius = r * 0.80f;
            inner.color = {1.0f, 0.98f, 0.86f, 0.96f};
            inner.age = 0.0f;
            inner.lifetime = 0.18f;
            inner.isCrit = true;
            inner.isHeavy = true;
            slashArcs_.push_back(inner);
        }
    } else {
        slashFlip_ = !slashFlip_;
        const float dir = slashFlip_ ? 1.0f : -1.0f;
        const float r = std::clamp(radius, 1.15f, 3.6f);
        const float tilt = dir * (isCrit ? 0.30f : (isHeavy ? 0.25f : 0.18f));

        // Primary blade crescent sweep
        VfxSlashArc primary;
        primary.pos = origin;
        primary.yaw = yaw;
        primary.tiltZ = tilt;
        primary.sweepDir = dir;
        primary.startAngle = isCrit ? -0.82f : -0.66f;
        primary.endAngle = isCrit ? 0.68f : 0.52f;
        primary.radius = r * (isCrit ? 1.18f : (isHeavy ? 1.08f : 0.96f));
        primary.color = color;
        primary.age = 0.0f;
        primary.lifetime = isCrit ? 0.24f : (isHeavy ? 0.21f : 0.16f);
        primary.isCrit = isCrit;
        primary.isHeavy = isHeavy;
        slashArcs_.push_back(primary);

        // Crits add a razor-bright inner core flash crescent slightly counter-tilted for extra impact depth
        if (isCrit) {
            VfxSlashArc core = primary;
            core.pos.y += 0.04f;
            core.tiltZ = tilt * 0.55f;
            core.radius = r * 0.90f;
            core.color = {1.0f, 0.98f, 0.88f, 1.0f};
            core.lifetime = 0.17f;
            slashArcs_.push_back(core);
        }
    }

    if (slashArcs_.size() > 64) {
        slashArcs_.erase(slashArcs_.begin(), slashArcs_.begin() + (slashArcs_.size() - 64));
    }
}

void SpellVfxSystem::spawn(std::string_view vfxKind, Vec3 worldPos, DamageSchool school, float radius) {
    spawnColoredBurst(vfxKind, worldPos, DamageSchoolColor(school), radius);
}

void SpellVfxSystem::spawnColoredBurst(std::string_view vfxKind, Vec3 worldPos, Color4 color, float radius) {
    Color4 baseCol = color;
    if (vfxKind == "proc_sheen") {
        const Color4 glow = color;
        rings_.push_back({worldPos, 0.25f, radius * 1.25f, glow, 0.0f, 0.70f});
        rings_.push_back({worldPos + Vec3{0.0f, 0.55f, 0.0f}, radius * 0.8f, radius * 0.35f, glow, 0.0f, 0.55f});
        beams_.push_back({worldPos, 0.42f, 0.06f, 3.4f, glow, 0.0f, 0.60f});
        addRisingColumnParticles(particles_, seed_, worldPos, 26, 0.65f, 2.6f, glow, 1.8f, 4.6f, 0.55f, 1.05f,
                                 {0.09f, 0.09f, 0.09f});
        for (int i = 0; i < 14; ++i) {
            const float ang = (2.0f * kPi * i) / 14.0f + nextRand01() * 0.2f;
            const float spd = 1.4f + nextRand01() * 1.8f;
            particles_.push_back({
                worldPos + Vec3{std::cos(ang) * 0.5f, nextRand01() * 0.8f, std::sin(ang) * 0.5f},
                {std::cos(ang) * spd, 1.8f + nextRand01() * 2.2f, std::sin(ang) * spd},
                -2.2f, ang, 7.5f,
                {0.14f, 0.14f, 0.14f}, {0.02f, 0.02f, 0.02f},
                glow, 0.0f, 0.55f + nextRand01() * 0.35f
            });
        }
        return;
    }
    if (vfxKind == "frost_nova") {
        baseCol = DamageSchoolColor(DamageSchool::Frost);
        rings_.push_back({worldPos, 0.5f, radius, {0.35f, 0.88f, 1.0f, 0.95f}, 0.0f, 0.65f});
        beams_.push_back({worldPos, 0.65f, 0.08f, 3.2f, {0.65f, 0.94f, 1.0f, 0.85f}, 0.0f, 0.45f});
        for (int i = 0; i < 20; ++i) {
            float ang = (2.0f * kPi * i) / 20.0f + nextRand01() * 0.25f;
            float spd = 2.5f + nextRand01() * (radius * 1.1f);
            particles_.push_back({
                worldPos + Vec3{std::cos(ang) * 0.3f, 0.2f, std::sin(ang) * 0.3f},
                {std::cos(ang) * spd, 2.2f + nextRand01() * 2.5f, std::sin(ang) * spd},
                -7.5f, ang, 6.0f,
                {0.14f, 0.48f, 0.14f}, {0.03f, 0.08f, 0.03f},
                {0.55f, 0.92f, 1.0f, 0.95f}, 0.0f, 0.65f + nextRand01() * 0.35f
            });
        }
    } else if (vfxKind == "fire_storm") {
        baseCol = DamageSchoolColor(DamageSchool::Fire);
        rings_.push_back({worldPos, 0.6f, radius, {1.0f, 0.42f, 0.10f, 0.95f}, 0.0f, 0.85f});
        beams_.push_back({worldPos, radius * 0.42f, 0.2f, 6.2f, {1.0f, 0.52f, 0.12f, 0.82f}, 0.0f, 0.72f});
        for (int i = 0; i < 26; ++i) {
            float ang = nextRand01() * 2.0f * kPi;
            float r = nextRand01() * radius * 0.75f;
            particles_.push_back({
                worldPos + Vec3{std::cos(ang) * r, 0.15f, std::sin(ang) * r},
                {std::cos(ang) * 1.2f, 3.8f + nextRand01() * 4.5f, std::sin(ang) * 1.2f},
                -1.8f, ang, 7.5f,
                {0.26f, 0.26f, 0.26f}, {0.04f, 0.04f, 0.04f},
                {1.0f, 0.55f + nextRand01() * 0.35f, 0.10f, 0.95f}, 0.0f, 0.65f + nextRand01() * 0.45f
            });
        }
    } else if (vfxKind == "blink") {
        rings_.push_back({worldPos, 0.2f, radius, {0.65f, 0.55f, 1.0f, 0.95f}, 0.0f, 0.55f});
        beams_.push_back({worldPos, 0.75f, 0.05f, 5.5f, {0.58f, 0.68f, 1.0f, 0.88f}, 0.0f, 0.55f});
        for (int i = 0; i < 16; ++i) {
            float ang = (2.0f * kPi * i) / 16.0f;
            particles_.push_back({
                worldPos + Vec3{std::cos(ang) * 0.7f, nextRand01() * 2.2f, std::sin(ang) * 0.7f},
                {std::cos(ang) * 2.6f, 1.8f, std::sin(ang) * 2.6f},
                0.0f, ang, 9.0f,
                {0.16f, 0.16f, 0.16f}, {0.02f, 0.02f, 0.02f},
                {0.78f, 0.72f, 1.0f, 0.95f}, 0.0f, 0.55f
            });
        }
    } else if (vfxKind == "polymorph") {
        rings_.push_back({worldPos, 0.3f, 2.2f, {1.0f, 0.75f, 0.96f, 0.95f}, 0.0f, 0.65f});
        for (int i = 0; i < 20; ++i) {
            float ang = nextRand01() * 2.0f * kPi;
            float spd = 1.0f + nextRand01() * 2.4f;
            particles_.push_back({
                worldPos + Vec3{0.0f, 0.6f, 0.0f},
                {std::cos(ang) * spd, 1.2f + nextRand01() * 2.0f, std::sin(ang) * spd},
                -1.2f, ang, 4.0f,
                {0.34f, 0.34f, 0.34f}, {0.05f, 0.05f, 0.05f},
                {0.98f, 0.86f, 0.98f, 0.92f}, 0.0f, 0.75f
            });
        }
    } else if (vfxKind == "shadow_bolt") {
        rings_.push_back({worldPos, 0.3f, radius, {0.72f, 0.25f, 1.0f, 0.95f}, 0.0f, 0.65f});
        beams_.push_back({worldPos, 0.55f, 0.06f, 3.8f, {0.52f, 0.15f, 0.82f, 0.85f}, 0.0f, 0.50f});
        for (int i = 0; i < 18; ++i) {
            float ang = (2.0f * kPi * i) / 18.0f;
            particles_.push_back({
                worldPos + Vec3{std::cos(ang) * 0.4f, 0.5f, std::sin(ang) * 0.4f},
                {std::cos(ang) * 3.2f, 1.5f + nextRand01() * 2.0f, std::sin(ang) * 3.2f},
                -3.0f, ang, 10.0f,
                {0.20f, 0.20f, 0.20f}, {0.03f, 0.03f, 0.03f},
                {0.76f, 0.32f, 1.0f, 0.95f}, 0.0f, 0.62f
            });
        }
    } else if (vfxKind == "entangling_roots") {
        rings_.push_back({worldPos, 0.4f, radius, {0.25f, 0.92f, 0.38f, 0.95f}, 0.0f, 0.85f});
        beams_.push_back({worldPos, 0.65f, 0.15f, 3.2f, {0.20f, 0.78f, 0.32f, 0.78f}, 0.0f, 0.75f});
        for (int i = 0; i < 18; ++i) {
            float ang = (2.0f * kPi * i) / 18.0f;
            float r = 0.4f + nextRand01() * (radius * 0.6f);
            particles_.push_back({
                worldPos + Vec3{std::cos(ang) * r, 0.1f, std::sin(ang) * r},
                {0.0f, 2.5f + nextRand01() * 2.2f, 0.0f},
                -0.8f, ang, 5.0f,
                {0.12f, 0.45f, 0.12f}, {0.04f, 0.12f, 0.04f},
                {0.30f, 0.94f, 0.42f, 0.95f}, 0.0f, 0.80f
            });
        }
    } else if (vfxKind == "thunder_clap" || vfxKind == "chain_lightning" || vfxKind == "war_stomp") {
        // Electric / ground-shatter heavy strike: cyan-violet or stone-amber shockwaves + jagged electric shards
        Color4 col = (vfxKind == "war_stomp")
            ? Color4{0.98f, 0.78f, 0.42f, 0.95f}
            : Color4{0.42f, 0.84f, 1.0f, 0.98f};
        rings_.push_back({worldPos, 0.35f, radius * 1.35f, col, 0.0f, 0.62f});
        rings_.push_back({worldPos, 0.15f, radius * 0.9f, {0.85f, 0.96f, 1.0f, 0.95f}, 0.0f, 0.45f});
        if (vfxKind != "war_stomp") {
            addBeamPillar(beams_, worldPos, 0.9f, 0.1f, 6.0f, {0.55f, 0.86f, 1.0f, 0.9f}, 0.38f);
            addBeamPillar(beams_, worldPos, 0.35f, 0.05f, 8.0f, {0.95f, 0.98f, 1.0f, 0.95f}, 0.28f);
        }
        addRadialParticles(*this, particles_, seed_, worldPos, 34, col, radius * 1.1f, radius * 2.4f,
                           vfxKind == "war_stomp" ? 4.5f : 5.5f, vfxKind == "war_stomp" ? -12.0f : -9.0f,
                           {0.24f, 0.24f, 0.24f}, {0.03f, 0.03f, 0.03f}, 0.45f, 0.85f, 0.4f, 11.0f);
    } else if (vfxKind == "battle_roar" || vfxKind == "bloodlust" || vfxKind == "shield_wall") {
        // War roar / bloodlust: crimson-orange sonic rings; shield_wall: golden-blue fortified rings
        Color4 col = (vfxKind == "shield_wall")
            ? Color4{0.45f, 0.82f, 1.0f, 0.95f}
            : (vfxKind == "bloodlust" ? Color4{1.0f, 0.16f, 0.14f, 0.96f} : Color4{1.0f, 0.46f, 0.16f, 0.95f});
        for (int k = 0; k < 3; ++k) {
            addRingBurst(rings_, worldPos + Vec3{0.0f, k * 0.35f, 0.0f}, 0.6f, radius * (1.1f + k * 0.15f),
                         col, 0.65f + k * 0.12f);
        }
        addBeamPillar(beams_, worldPos, 1.1f, 0.25f, 3.6f, {col.r, col.g, col.b, 0.62f}, 0.6f);
        addRadialParticles(*this, particles_, seed_, worldPos, 26, col, 4.5f, 8.5f, 2.8f, -3.5f,
                           {0.3f, 0.22f, 0.22f}, {0.04f, 0.03f, 0.03f}, 0.55f, 0.9f, 0.6f, 6.0f);
    } else if (vfxKind == "arcane_explosion" || vfxKind == "arcane_missiles") {
        Color4 col{0.72f, 0.38f, 1.0f, 0.96f};
        Color4 bright{0.88f, 0.72f, 1.0f, 0.95f};
        rings_.push_back({worldPos, 0.3f, radius * 1.25f, col, 0.0f, 0.68f});
        rings_.push_back({worldPos, 0.2f, radius * 0.85f, bright, 0.0f, 0.5f});
        beams_.push_back({worldPos, radius * 0.5f, 0.15f, 5.2f, {0.64f, 0.32f, 1.0f, 0.75f}, 0.0f, 0.6f});
        addRadialParticles(*this, particles_, seed_, worldPos, 32, bright, radius * 1.4f, radius * 3.0f,
                           2.6f, -1.5f, {0.28f, 0.18f, 0.36f}, {0.04f, 0.02f, 0.06f}, 0.6f, 1.0f, 0.35f, 9.0f);
    } else if (vfxKind == "pyroblast" || vfxKind == "lava_burst" || vfxKind == "meteor_shower") {
        // Molten meteor/fireball impact: fiery magma shockwaves + thick ember column + heavy ballistic lava chunks
        float powerScale = (vfxKind == "meteor_shower") ? 1.35f : 1.0f;
        rings_.push_back({worldPos, 0.5f, radius * 1.4f * powerScale, {1.0f, 0.36f, 0.08f, 0.96f}, 0.0f, 0.85f});
        rings_.push_back({worldPos, 0.3f, radius * 0.95f, {1.0f, 0.82f, 0.28f, 0.95f}, 0.0f, 0.55f});
        addBeamPillar(beams_, worldPos, radius * 0.45f, radius * 0.12f, 7.5f * powerScale, {1.0f, 0.45f, 0.1f, 0.88f}, 0.78f);
        addRadialParticles(*this, particles_, seed_, worldPos, 36, {1.0f, 0.52f, 0.12f, 0.96f},
                           radius * 0.9f, radius * 2.5f, 5.5f, -11.0f,
                           {0.34f, 0.3f, 0.28f}, {0.06f, 0.04f, 0.03f}, 0.75f, 1.2f, radius * 0.35f, 5.0f);
        addRisingColumnParticles(particles_, seed_, worldPos, 24, radius * 0.55f, 5.0f, {1.0f, 0.75f, 0.22f, 0.9f}, 3.5f, 7.0f, 0.6f, 1.1f, {0.22f, 0.18f, 0.16f});
    } else if (vfxKind == "mind_blast" || vfxKind == "shadow_nova") {
        // Psychic / shadow burst: magenta-violet shock rings + dark void column + shadowy shards
        Color4 col = (vfxKind == "mind_blast") ? Color4{0.86f, 0.22f, 1.0f, 0.96f} : Color4{0.48f, 0.14f, 0.85f, 0.96f};
        for (int k = 0; k < 2; ++k) {
            rings_.push_back({worldPos, 0.25f, radius * (1.25f - k * 0.25f), col, 0.0f, 0.6f + k * 0.15f});
        }
        addBeamPillar(beams_, worldPos, 0.7f, 0.08f, 4.4f, {0.45f, 0.08f, 0.7f, 0.85f}, 0.55f);
        addRadialParticles(*this, particles_, seed_, worldPos, 28, col, 4.0f, 8.5f, 1.8f, -2.0f,
                           {0.26f, 0.2f, 0.3f}, {0.03f, 0.02f, 0.05f}, 0.5f, 0.85f, 0.3f, 12.0f);
    } else if (vfxKind == "devouring_plague" || vfxKind == "soul_siphon" || vfxKind == "chaos_bolt") {
        // Fel / plague magic: sickly emerald ground rings + fel flame column + swirling green soul motes
        Color4 col = (vfxKind == "chaos_bolt") ? Color4{0.35f, 1.0f, 0.42f, 0.96f} : Color4{0.48f, 0.95f, 0.36f, 0.92f};
        rings_.push_back({worldPos, 0.3f, radius * 1.2f, col, 0.0f, 0.95f});
        rings_.push_back({worldPos, 0.2f, radius * 0.8f, {0.55f, 0.18f, 0.85f, 0.88f}, 0.0f, 0.7f});
        addBeamPillar(beams_, worldPos, radius * 0.38f, 0.12f, 4.6f, {0.3f, 0.92f, 0.35f, 0.7f}, 0.85f);
        addRadialParticles(*this, particles_, seed_, worldPos, 30, col, 1.2f, 3.6f, 2.5f, -0.6f,
                           {0.28f, 0.28f, 0.24f}, {0.04f, 0.06f, 0.04f}, 0.8f, 1.25f, radius * 0.4f, 4.5f);
    } else if (vfxKind == "charge_rush" || vfxKind == "shadow_step") {
        // Dash displacement VFX: double directional ring + fast streaking particles
        Color4 col = (vfxKind == "charge_rush") ? Color4{1.0f, 0.48f, 0.16f, 0.95f} : Color4{0.62f, 0.2f, 1.0f, 0.95f};
        rings_.push_back({worldPos, 0.3f, radius * 1.15f, col, 0.0f, 0.5f});
        rings_.push_back({worldPos, 0.2f, radius * 0.8f, col, 0.0f, 0.36f});
        addBeamPillar(beams_, worldPos, 0.65f, 0.12f, 3.2f, {col.r, col.g, col.b, 0.6f}, 0.4f);
        addRadialParticles(*this, particles_, seed_, worldPos, 22, col, 5.5f, 10.0f, 1.6f, -2.5f,
                           {0.22f, 0.2f, 0.22f}, {0.03f, 0.03f, 0.03f}, 0.35f, 0.6f, 0.35f, 10.0f);
    } else if (vfxKind == "whirlwind_blades" || vfxKind == "poison_fan" || vfxKind == "eviscerate") {
        // Physical slashing AOE: fast spinning steel / venom-green / blood-crimson blades & slash rings
        Color4 col = (vfxKind == "poison_fan")
            ? Color4{0.36f, 1.0f, 0.28f, 0.95f}
            : (vfxKind == "eviscerate" ? Color4{0.98f, 0.12f, 0.18f, 0.96f} : Color4{1.0f, 0.62f, 0.34f, 0.92f});
        for (int k = 0; k < 3; ++k) {
            rings_.push_back({worldPos, 0.3f + k * 0.25f, radius * (1.15f - k * 0.12f), col, 0.0f, 0.48f + k * 0.12f});
        }
        addRadialParticles(*this, particles_, seed_, worldPos, 32, col, 6.0f, 11.0f, 1.2f, -4.0f,
                           {0.34f, 0.12f, 0.08f}, {0.03f, 0.03f, 0.03f}, 0.4f, 0.72f, radius * 0.28f, 22.0f);
    } else if (vfxKind == "holy_nova" || vfxKind == "judgement") {
        // Radiant holy smite: brilliant golden-white rings + towering light pillar + ascending light sparks
        rings_.push_back({worldPos, 0.3f, radius * 1.35f, {1.0f, 0.88f, 0.4f, 0.96f}, 0.0f, 0.78f});
        rings_.push_back({worldPos, 0.2f, radius * 0.85f, {1.0f, 0.98f, 0.82f, 0.95f}, 0.0f, 0.55f});
        float h = (vfxKind == "judgement") ? 8.5f : 5.8f;
        addBeamPillar(beams_, worldPos, radius * 0.42f, radius * 0.12f, h, {1.0f, 0.92f, 0.62f, 0.88f}, 0.85f);
        addBeamPillar(beams_, worldPos, radius * 0.16f, 0.06f, h * 1.1f, {1.0f, 1.0f, 0.92f, 0.95f}, 0.55f);
        addRisingColumnParticles(particles_, seed_, worldPos, 28, radius * 0.6f, h, {1.0f, 0.93f, 0.62f, 0.92f}, 3.0f, 6.5f, 0.6f, 1.05f, {0.24f, 0.22f, 0.16f});
    } else if (vfxKind == "consecration" || vfxKind == "devotion_aura") {
        // Persistent golden ground seal: expanding golden circle + gentle slow-rising motes
        Color4 col = (vfxKind == "consecration") ? Color4{1.0f, 0.82f, 0.3f, 0.92f} : Color4{1.0f, 0.9f, 0.55f, 0.78f};
        rings_.push_back({worldPos, radius * 0.3f, radius * 1.15f, col, 0.0f, 1.15f});
        rings_.push_back({worldPos, radius * 0.2f, radius * 0.85f, col, 0.0f, 0.85f});
        addRisingColumnParticles(particles_, seed_, worldPos, 24, radius * 0.85f, 2.8f, col, 1.2f, 2.6f, 0.9f, 1.4f, {0.14f, 0.14f, 0.12f});
    } else if (vfxKind == "shield_barrier") {
        // Translucent arcane-gold protective dome feel: multi-layered soft rings & upward arc motes
        Color4 col{0.36f, 0.78f, 1.0f, 0.92f};
        rings_.push_back({worldPos, 0.6f, radius * 1.1f, col, 0.0f, 0.9f});
        rings_.push_back({worldPos, 0.4f, radius * 0.9f, {0.95f, 0.85f, 0.45f, 0.88f}, 0.0f, 0.75f});
        addBeamPillar(beams_, worldPos, radius * 0.9f, radius * 0.85f, 1.9f, {0.4f, 0.78f, 1.0f, 0.42f}, 0.8f);
        addRisingColumnParticles(particles_, seed_, worldPos, 20, radius * 0.85f, 2.5f, col, 1.5f, 3.0f, 0.7f, 1.1f, {0.18f, 0.2f, 0.24f});
    } else if (vfxKind == "moonfire" || vfxKind == "starfall") {
        // Lunar / starlight magic: silver-blue moonbeam from above + icy blue ground ripples + falling star sparks
        Color4 col = (vfxKind == "moonfire") ? Color4{0.55f, 0.86f, 1.0f, 0.95f} : Color4{0.58f, 0.64f, 1.0f, 0.95f};
        rings_.push_back({worldPos, 0.25f, radius * 1.2f, col, 0.0f, 0.85f});
        rings_.push_back({worldPos, 0.2f, radius * 0.7f, {0.88f, 0.95f, 1.0f, 0.9f}, 0.0f, 0.6f});
        addBeamPillar(beams_, worldPos, 0.65f, 0.25f, 9.0f, {0.6f, 0.86f, 1.0f, 0.82f}, 0.95f);
        addRisingColumnParticles(particles_, seed_, worldPos, 26, radius * 0.75f, 7.5f, col, -5.5f, -2.5f, 0.75f, 1.2f, {0.2f, 0.22f, 0.28f});
    } else if (vfxKind == "frost_shock") {
        // Sharp ice-shard burst: frost rings + jagged ice crystal particles launched outward and upward
        rings_.push_back({worldPos, 0.2f, radius * 1.25f, {0.42f, 0.88f, 1.0f, 0.96f}, 0.0f, 0.7f});
        rings_.push_back({worldPos, 0.15f, radius * 0.8f, {0.85f, 0.96f, 1.0f, 0.95f}, 0.0f, 0.45f});
        addBeamPillar(beams_, worldPos, radius * 0.35f, 0.08f, 4.2f, {0.62f, 0.92f, 1.0f, 0.75f}, 0.55f);
        addRadialParticles(*this, particles_, seed_, worldPos, 26, {0.62f, 0.92f, 1.0f, 0.96f}, radius * 1.2f, radius * 2.8f,
                           3.6f, -12.0f, {0.3f, 0.22f, 0.28f}, {0.05f, 0.05f, 0.08f}, 0.5f, 0.85f, 0.2f, 3.0f);
    } else if (vfxKind == "dispel_magic") {
        // Cleansing magic wave: bright cyan-white expanding rings + dispersing rune motes
        rings_.push_back({worldPos, 0.3f, radius * 1.25f, {0.75f, 0.96f, 1.0f, 0.95f}, 0.0f, 0.75f});
        rings_.push_back({worldPos, 0.2f, radius * 0.9f, {1.0f, 0.96f, 0.75f, 0.9f}, 0.0f, 0.6f});
        addRadialParticles(*this, particles_, seed_, worldPos, 28, {0.85f, 0.98f, 1.0f, 0.94f}, 3.0f, 7.5f,
                           2.4f, 0.0f, {0.2f, 0.2f, 0.18f}, {0.02f, 0.02f, 0.02f}, 0.6f, 0.95f, 0.35f, 5.0f);
    } else if (vfxKind == "summon_portal") {
        // Summoning portal: twin emerald-violet rings + tall magical gateway column + spiraling soul motes
        rings_.push_back({worldPos, 0.3f, radius * 1.25f, {0.32f, 1.0f, 0.55f, 0.95f}, 0.0f, 1.15f});
        rings_.push_back({worldPos, 0.25f, radius * 0.95f, {0.72f, 0.38f, 1.0f, 0.92f}, 0.0f, 1.0f});
        addBeamPillar(beams_, worldPos, radius * 0.62f, radius * 0.35f, 4.8f, {0.35f, 0.95f, 0.55f, 0.62f}, 1.2f);
        addRisingColumnParticles(particles_, seed_, worldPos, 34, radius * 0.85f, 4.5f, {0.52f, 1.0f, 0.65f, 0.95f}, 2.2f, 4.8f, 0.8f, 1.3f, {0.24f, 0.24f, 0.24f});
    } else if (vfxKind == "level_up" || vfxKind == "craft") {
        // Dedicated branches so level-up and crafting don't fall into generic orange burst
        Color4 col = (vfxKind == "level_up") ? Color4{1.0f, 0.88f, 0.34f, 0.96f} : Color4{1.0f, 0.58f, 0.18f, 0.95f};
        rings_.push_back({worldPos, 0.4f, radius * 1.2f, col, 0.0f, 0.9f});
        rings_.push_back({worldPos, 0.3f, radius * 0.85f, {1.0f, 0.96f, 0.78f, 0.9f}, 0.0f, 0.65f});
        addBeamPillar(beams_, worldPos, 0.85f, 0.18f, 6.8f, {col.r, col.g, col.b, 0.85f}, 0.95f);
        addRisingColumnParticles(particles_, seed_, worldPos, 30, radius * 0.65f, 5.5f, col, 3.0f, 6.5f, 0.7f, 1.15f, {0.22f, 0.2f, 0.16f});
    } else if (vfxKind == "blizzard" || vfxKind == "ice_block") {
        // WoW Blizzard (falling icicle shards across wide radius) / Ice Block (crystalline ice prison pillar)
        Color4 col{0.48f, 0.90f, 1.0f, 0.96f};
        rings_.push_back({worldPos, 0.4f, radius * 1.15f, col, 0.0f, 0.95f});
        if (vfxKind == "ice_block") {
            addBeamPillar(beams_, worldPos, 1.15f, 1.05f, 2.8f, {0.55f, 0.92f, 1.0f, 0.72f}, 1.3f);
            addRisingColumnParticles(particles_, seed_, worldPos, 24, 1.0f, 2.5f, col, 1.2f, 2.8f, 0.8f, 1.3f, {0.2f, 0.35f, 0.2f});
        } else {
            addBeamPillar(beams_, worldPos, radius * 0.6f, radius * 0.2f, 7.5f, {0.42f, 0.84f, 1.0f, 0.38f}, 0.9f);
            for (int i = 0; i < 36; ++i) {
                float ang = nextRand01() * 2.0f * kPi;
                float r = nextRand01() * radius * 0.9f;
                particles_.push_back({
                    worldPos + Vec3{std::cos(ang) * r, 6.5f + nextRand01() * 4.0f, std::sin(ang) * r},
                    {0.3f, -11.0f - nextRand01() * 4.0f, 0.3f},
                    -2.0f, ang, 3.0f, {0.14f, 0.65f, 0.14f}, {0.06f, 0.2f, 0.06f}, col, 0.0f, 0.75f
                });
            }
        }
    } else if (vfxKind == "bladestorm" || vfxKind == "divine_storm") {
        Color4 col = (vfxKind == "divine_storm") ? Color4{1.0f, 0.88f, 0.35f, 0.96f} : Color4{0.92f, 0.95f, 1.0f, 0.95f};
        for (int k = 0; k < 4; ++k) {
            rings_.push_back({worldPos + Vec3{0.0f, k * 0.45f, 0.0f}, 0.4f, radius * 1.1f, col, 0.0f, 0.65f + k * 0.1f});
        }
        addRadialParticles(*this, particles_, seed_, worldPos + Vec3{0.0f, 0.8f, 0.0f}, 36, col, 6.5f, 11.5f, 0.6f, -1.0f,
                           {0.42f, 0.10f, 0.10f}, {0.05f, 0.03f, 0.03f}, 0.45f, 0.75f, radius * 0.4f, 28.0f);
    } else if (vfxKind == "infernal") {
        // Burning Legion green fel meteor slamming down!
        Color4 fel{0.25f, 1.0f, 0.32f, 0.98f};
        rings_.push_back({worldPos, 0.5f, radius * 1.5f, fel, 0.0f, 1.05f});
        rings_.push_back({worldPos, 0.3f, radius * 1.0f, {1.0f, 0.45f, 0.1f, 0.92f}, 0.0f, 0.8f});
        addBeamPillar(beams_, worldPos, 1.4f, 0.3f, 10.5f, fel, 0.95f);
        addRadialParticles(*this, particles_, seed_, worldPos, 38, fel, 4.0f, 10.0f, 6.0f, -11.0f,
                           {0.36f, 0.36f, 0.36f}, {0.05f, 0.05f, 0.05f}, 0.7f, 1.2f, 0.5f, 9.0f);
    } else if (vfxKind == "avenging_wings") {
        Color4 gold{1.0f, 0.88f, 0.28f, 0.98f};
        rings_.push_back({worldPos, 0.3f, 3.2f, gold, 0.0f, 0.95f});
        addBeamPillar(beams_, worldPos, 0.9f, 0.25f, 7.5f, gold, 1.05f);
        addBeamPillar(beams_, worldPos + Vec3{-0.9f, 0.4f, 0.0f}, 0.35f, 0.15f, 4.0f, gold, 1.05f);
        addBeamPillar(beams_, worldPos + Vec3{ 0.9f, 0.4f, 0.0f}, 0.35f, 0.15f, 4.0f, gold, 1.05f);
        addRisingColumnParticles(particles_, seed_, worldPos, 32, 1.6f, 5.5f, gold, 3.2f, 6.2f, 0.7f, 1.1f, {0.22f, 0.28f, 0.12f});
    } else if (vfxKind == "tranquility" || vfxKind == "healing_rain" || vfxKind == "hurricane") {
        Color4 col = (vfxKind == "hurricane") ? Color4{0.62f, 0.86f, 0.98f, 0.9f}
                   : (vfxKind == "healing_rain" ? Color4{0.35f, 0.88f, 1.0f, 0.92f} : Color4{0.32f, 1.0f, 0.52f, 0.94f});
        rings_.push_back({worldPos, 0.6f, radius * 1.15f, col, 0.0f, 1.1f});
        addRisingColumnParticles(particles_, seed_, worldPos, 34, radius * 0.85f, 6.0f, col,
                                 vfxKind == "tranquility" ? 2.5f : -4.5f, vfxKind == "tranquility" ? 5.2f : -2.0f,
                                 0.75f, 1.25f, {0.16f, 0.32f, 0.16f});
    } else if (vfxKind == "psychic_scream" || vfxKind == "vanish") {
        Color4 col = (vfxKind == "vanish") ? Color4{0.38f, 0.28f, 0.52f, 0.92f} : Color4{0.82f, 0.22f, 1.0f, 0.95f};
        rings_.push_back({worldPos, 0.2f, radius * 1.3f, col, 0.0f, 0.65f});
        addRadialParticles(*this, particles_, seed_, worldPos, 26, col, 3.5f, 8.0f, 1.6f, -1.2f,
                           {0.28f, 0.28f, 0.28f}, {0.03f, 0.03f, 0.03f}, 0.5f, 0.85f, 0.3f, 8.0f);
    } else if (vfxKind == "execute" || vfxKind == "mortal_strike" || vfxKind == "kidney_shot") {
        // Heavy crimson execution / bleed strike
        Color4 col = (vfxKind == "kidney_shot")
            ? Color4{0.78f, 0.22f, 0.88f, 0.96f}
            : Color4{0.96f, 0.14f, 0.14f, 0.98f};
        rings_.push_back({worldPos, 0.25f, radius * 1.25f, col, 0.0f, 0.58f});
        rings_.push_back({worldPos, 0.15f, radius * 0.8f, {1.0f, 0.72f, 0.32f, 0.92f}, 0.0f, 0.42f});
        if (vfxKind == "execute") {
            addBeamPillar(beams_, worldPos, 0.85f, 0.12f, 7.2f, col, 0.62f);
        }
        addRadialParticles(*this, particles_, seed_, worldPos + Vec3{0.0f, 0.4f, 0.0f}, 30, col, 4.5f, 9.5f,
                           3.2f, -9.5f, {0.32f, 0.14f, 0.12f}, {0.04f, 0.03f, 0.03f}, 0.42f, 0.78f, 0.3f, 14.0f);
    } else if (vfxKind == "earthquake") {
        // Tectonic earth-shatter shockwaves + rising rocky debris pillars
        Color4 earth{0.88f, 0.62f, 0.28f, 0.96f};
        rings_.push_back({worldPos, 0.5f, radius * 1.3f, earth, 0.0f, 0.85f});
        rings_.push_back({worldPos, 0.3f, radius * 0.85f, {0.62f, 0.42f, 0.20f, 0.92f}, 0.0f, 0.68f});
        addRadialParticles(*this, particles_, seed_, worldPos, 36, earth, 2.5f, 7.0f, 6.2f, -15.0f,
                           {0.34f, 0.48f, 0.30f}, {0.08f, 0.10f, 0.08f}, 0.55f, 1.0f, radius * 0.5f, 6.0f);
    } else if (vfxKind == "typhoon") {
        // Gale-force emerald/cyan wind burst
        Color4 wind{0.48f, 0.95f, 0.78f, 0.92f};
        for (int k = 0; k < 3; ++k) {
            rings_.push_back({worldPos + Vec3{0.0f, k * 0.5f, 0.0f}, 0.4f, radius * (1.25f + k * 0.1f), wind, 0.0f, 0.62f + k * 0.08f});
        }
        addRadialParticles(*this, particles_, seed_, worldPos + Vec3{0.0f, 0.6f, 0.0f}, 32, wind, 7.5f, 13.0f,
                           2.0f, -1.5f, {0.36f, 0.14f, 0.22f}, {0.04f, 0.03f, 0.04f}, 0.45f, 0.8f, 0.5f, 18.0f);
    } else if (vfxKind == "hammer_of_justice" || vfxKind == "lay_on_hands" || vfxKind == "penance") {
        // Towering radiant golden-white judgement / miracle light column
        Color4 gold = (vfxKind == "lay_on_hands") ? Color4{1.0f, 0.96f, 0.65f, 0.98f} : Color4{1.0f, 0.86f, 0.30f, 0.98f};
        rings_.push_back({worldPos, 0.25f, radius * 1.2f, gold, 0.0f, 0.82f});
        addBeamPillar(beams_, worldPos, 0.95f, 0.18f, vfxKind == "lay_on_hands" ? 10.5f : 7.8f, gold, 0.88f);
        addRisingColumnParticles(particles_, seed_, worldPos, 30, radius * 0.55f, 6.5f, gold, 3.5f, 7.2f, 0.6f, 1.05f, {0.22f, 0.26f, 0.16f});
    } else if (vfxKind == "death_coil" || vfxKind == "hellfire") {
        // Death Coil (fel-shadow burst) / Hellfire (blazing infernal ring)
        Color4 col = (vfxKind == "hellfire") ? Color4{1.0f, 0.36f, 0.08f, 0.96f} : Color4{0.34f, 0.96f, 0.48f, 0.96f};
        rings_.push_back({worldPos, 0.3f, radius * 1.25f, col, 0.0f, 0.72f});
        addBeamPillar(beams_, worldPos, radius * 0.36f, 0.12f, 4.8f, col, 0.65f);
        addRadialParticles(*this, particles_, seed_, worldPos, 28, col, 2.5f, 7.5f, 3.2f, -3.5f,
                           {0.28f, 0.28f, 0.24f}, {0.04f, 0.04f, 0.04f}, 0.55f, 0.95f, radius * 0.35f, 9.0f);
    } else if (vfxKind == "cone_of_cold") {
        // Cone of Cold: razor-sharp frost fan shockwaves + freezing mist & ice shards
        Color4 iceCore{0.42f, 0.90f, 1.0f, 0.96f};
        Color4 iceMist{0.78f, 0.96f, 1.0f, 0.88f};
        for (int k = 0; k < 3; ++k) {
            rings_.push_back({worldPos + Vec3{0.0f, 0.25f + k * 0.28f, 0.0f}, 0.35f, radius * (0.75f + k * 0.22f),
                              (k == 1) ? iceMist : iceCore, 0.0f, 0.48f + k * 0.10f});
        }
        addRadialParticles(*this, particles_, seed_, worldPos + Vec3{0.0f, 0.65f, 0.0f}, 38, iceCore,
                           6.5f, 13.5f, 1.8f, -5.0f,
                           {0.22f, 0.34f, 0.18f}, {0.03f, 0.05f, 0.03f}, 0.42f, 0.78f, radius * 0.25f, 16.0f);
    } else if (vfxKind == "frostbolt" || vfxKind == "summon_wolves") {
        // Crisp azure frost / spirit wolf summoning ring
        Color4 col = (vfxKind == "summon_wolves") ? Color4{0.30f, 0.76f, 1.0f, 0.96f} : Color4{0.48f, 0.92f, 1.0f, 0.96f};
        rings_.push_back({worldPos, 0.2f, radius * 1.15f, col, 0.0f, 0.65f});
        addBeamPillar(beams_, worldPos, 0.6f, 0.12f, 4.5f, col, 0.55f);
        addRadialParticles(*this, particles_, seed_, worldPos, 24, col, 3.0f, 7.5f, 2.4f, -6.0f,
                           {0.20f, 0.34f, 0.20f}, {0.04f, 0.06f, 0.04f}, 0.45f, 0.8f, 0.3f, 7.0f);
    } else if (vfxKind == "sulfuras_slam" || vfxKind == "infernal_crash") {
        // Heavy molten meteor/hammer crater: double fiery shockwave + magma pillar + ballistic lava boulders
        Color4 col{1.0f, 0.44f, 0.10f, 0.96f};
        rings_.push_back({worldPos, 0.4f, radius * 1.4f, col, 0.0f, 0.85f});
        rings_.push_back({worldPos, 0.25f, radius * 0.95f, {1.0f, 0.84f, 0.32f, 0.92f}, 0.0f, 0.58f});
        addBeamPillar(beams_, worldPos, radius * 0.52f, radius * 0.14f, 7.2f, {1.0f, 0.46f, 0.1f, 0.85f}, 0.8f);
        addRadialParticles(*this, particles_, seed_, worldPos, 38, {1.0f, 0.56f, 0.16f, 0.96f},
                           radius * 1.0f, radius * 2.8f, 5.2f, -12.0f,
                           {0.36f, 0.3f, 0.26f}, {0.06f, 0.04f, 0.03f}, 0.7f, 1.15f, radius * 0.3f, 6.0f);
        addRisingColumnParticles(particles_, seed_, worldPos, 22, radius * 0.5f, 4.5f, {1.0f, 0.72f, 0.2f, 0.9f}, 3.0f, 6.0f, 0.6f, 1.0f, {0.24f, 0.2f, 0.16f});
    } else if (vfxKind == "frostmourne_reap") {
        // Icy runeblade cleave: sharp blue-white slash ring + frost nova pillar + scattering ice splinters
        Color4 col{0.45f, 0.88f, 1.0f, 0.96f};
        rings_.push_back({worldPos, 0.35f, radius * 1.35f, col, 0.0f, 0.68f});
        rings_.push_back({worldPos, 0.2f, radius * 0.9f, {0.85f, 0.97f, 1.0f, 0.94f}, 0.0f, 0.46f});
        addBeamPillar(beams_, worldPos, radius * 0.32f, 0.08f, 5.2f, {0.38f, 0.82f, 1.0f, 0.78f}, 0.62f);
        addRadialParticles(*this, particles_, seed_, worldPos, 34, {0.68f, 0.92f, 1.0f, 0.96f},
                           radius * 1.4f, radius * 3.0f, 3.0f, -10.0f,
                           {0.32f, 0.2f, 0.3f}, {0.04f, 0.06f, 0.08f}, 0.5f, 0.85f, 0.25f, 9.0f);
    } else if (vfxKind == "blood_pool") {
        // Mythic+ Sanguine blood pool: the liquid sheet draws the exact hazard footprint; add only subtle dark blood mist.
        addRisingColumnParticles(particles_, seed_, worldPos, 8, radius * 0.68f, 0.75f, {0.48f, 0.05f, 0.08f, 0.26f}, 0.25f, 0.55f, 0.6f, 0.95f, {0.12f, 0.02f, 0.04f});
    } else if (vfxKind == "defile_ground") {
        // Necrotic defilement pool: lingering toxic green-black ground rings + rising plague miasma particles
        Color4 col{0.32f, 0.88f, 0.38f, 0.9f};
        rings_.push_back({worldPos, radius * 0.35f, radius * 1.2f, col, 0.0f, 1.35f});
        rings_.push_back({worldPos, radius * 0.25f, radius * 0.85f, {0.2f, 0.52f, 0.3f, 0.88f}, 0.0f, 1.1f});
        addRisingColumnParticles(particles_, seed_, worldPos, 36, radius * 0.9f, 3.6f, col, 1.0f, 2.6f, 0.95f, 1.45f, {0.32f, 0.34f, 0.3f});
        addRadialParticles(*this, particles_, seed_, worldPos, 20, {0.5f, 0.95f, 0.42f, 0.92f},
                           2.2f, 5.5f, 2.0f, -0.8f, {0.22f, 0.24f, 0.2f}, {0.03f, 0.05f, 0.03f}, 0.7f, 1.1f, 0.3f, 4.0f);
    } else if (vfxKind == "fel_flame_nova" || vfxKind == "doom_bolt") {
        // Fel-green demonic fire nova: vivid emerald shock rings + fel flame column + spinning green embers
        Color4 col{0.32f, 1.0f, 0.36f, 0.96f};
        rings_.push_back({worldPos, 0.3f, radius * 1.3f, col, 0.0f, 0.78f});
        rings_.push_back({worldPos, 0.2f, radius * 0.88f, {0.72f, 1.0f, 0.58f, 0.9f}, 0.0f, 0.56f});
        addBeamPillar(beams_, worldPos, radius * 0.44f, 0.12f, 5.8f, {0.3f, 1.0f, 0.4f, 0.8f}, 0.72f);
        addRadialParticles(*this, particles_, seed_, worldPos, 32, col, radius * 1.2f, radius * 2.6f,
                           3.2f, -2.5f, {0.28f, 0.26f, 0.24f}, {0.04f, 0.06f, 0.04f}, 0.6f, 1.0f, 0.35f, 11.0f);
    } else if (vfxKind == "shadow_fury" || vfxKind == "soul_rend") {
        // Shadow magic explosion / soul chain rend: deep purple-violet rings + dark energy spikes
        Color4 col = (vfxKind == "soul_rend") ? Color4{0.86f, 0.26f, 1.0f, 0.95f} : Color4{0.62f, 0.22f, 0.98f, 0.95f};
        for (int k = 0; k < 3; ++k) {
            rings_.push_back({worldPos, 0.25f, radius * (1.25f - k * 0.2f), col, 0.0f, 0.52f + k * 0.14f});
        }
        addBeamPillar(beams_, worldPos, radius * 0.4f, 0.08f, 4.8f, {0.42f, 0.12f, 0.72f, 0.82f}, 0.68f);
        addRadialParticles(*this, particles_, seed_, worldPos, 30, col, radius * 1.3f, radius * 2.8f,
                           2.6f, -4.0f, {0.28f, 0.18f, 0.34f}, {0.04f, 0.02f, 0.06f}, 0.55f, 0.9f, 0.3f, 13.0f);
    } else if (vfxKind == "draconic_breath") {
        // Dragon shadow-flame breath: sweeping flame wave + dense ember cone + dark smoke chunks
        rings_.push_back({worldPos, 0.5f, radius * 1.25f, {1.0f, 0.42f, 0.1f, 0.94f}, 0.0f, 0.78f});
        addBeamPillar(beams_, worldPos, radius * 0.5f, radius * 0.2f, 4.2f, {1.0f, 0.48f, 0.14f, 0.65f}, 0.62f);
        addRadialParticles(*this, particles_, seed_, worldPos, 42, {1.0f, 0.46f, 0.12f, 0.95f},
                           radius * 1.6f, radius * 3.2f, 1.6f, -0.8f,
                           {0.38f, 0.28f, 0.24f}, {0.08f, 0.06f, 0.05f}, 0.55f, 0.95f, 0.45f, 8.0f);
    } else if (vfxKind == "carrion_swarm") {
        // Swarm of carrion bats: wide radial fan of flapping dark-purple bat particles with long lateral travel
        addRadialParticles(*this, particles_, seed_, worldPos, 38, {0.64f, 0.28f, 0.88f, 0.94f},
                           radius * 1.5f, radius * 3.4f, 1.5f, -0.4f,
                           {0.34f, 0.22f, 0.36f}, {0.06f, 0.04f, 0.08f}, 0.8f, 1.3f, 0.4f, 24.0f);
        rings_.push_back({worldPos, 0.35f, radius * 1.15f, {0.6f, 0.26f, 0.86f, 0.75f}, 0.0f, 0.7f});
    } else if (vfxKind == "hunter_aimed_shot") {
        // Piercing power shot: emerald-gold lance pillar + razor splinters radiating outward
        Color4 col{0.56f, 1.0f, 0.42f, 0.96f};
        rings_.push_back({worldPos, 0.2f, radius * 1.3f, {0.92f, 0.86f, 0.36f, 0.95f}, 0.0f, 0.6f});
        rings_.push_back({worldPos, 0.15f, radius * 0.8f, col, 0.0f, 0.45f});
        addBeamPillar(beams_, worldPos, radius * 0.32f, 0.06f, 7.2f, {0.78f, 1.0f, 0.56f, 0.88f}, 0.55f);
        addRadialParticles(*this, particles_, seed_, worldPos, 36, col, 7.5f, 15.0f, 1.8f, -6.5f,
                           {0.26f, 0.12f, 0.1f}, {0.03f, 0.02f, 0.02f}, 0.35f, 0.65f, radius * 0.2f, 26.0f);
    } else if (vfxKind == "hunter_multi_shot") {
        // Volley of fletched arrows fanning across target area: layered slash rings & fan of bright streaks
        for (int k = 0; k < 3; ++k) {
            rings_.push_back({worldPos, 0.3f + k * 0.3f, radius * (1.2f - k * 0.15f), {0.58f, 0.96f, 0.46f, 0.94f}, 0.0f, 0.55f + k * 0.1f});
        }
        addRadialParticles(*this, particles_, seed_, worldPos, 40, {0.72f, 1.0f, 0.48f, 0.96f},
                           8.0f, 16.0f, 1.6f, -5.0f,
                           {0.3f, 0.1f, 0.08f}, {0.03f, 0.02f, 0.02f}, 0.38f, 0.7f, radius * 0.35f, 20.0f);
    } else if (vfxKind == "hunter_freezing_trap") {
        // Freezing trap snap: arcane-frost hexagonal ice crystal burst + cold mist ring
        Color4 ice{0.38f, 0.88f, 1.0f, 0.96f};
        rings_.push_back({worldPos, 0.2f, radius * 1.35f, ice, 0.0f, 0.85f});
        rings_.push_back({worldPos, 0.15f, radius * 0.85f, {0.85f, 0.98f, 1.0f, 0.95f}, 0.0f, 0.55f});
        addBeamPillar(beams_, worldPos, radius * 0.42f, radius * 0.1f, 3.8f, {0.5f, 0.92f, 1.0f, 0.7f}, 0.65f);
        addRadialParticles(*this, particles_, seed_, worldPos, 34, {0.72f, 0.96f, 1.0f, 0.96f},
                           radius * 1.2f, radius * 3.0f, 1.4f, -4.5f,
                           {0.32f, 0.24f, 0.2f}, {0.03f, 0.03f, 0.04f}, 0.5f, 0.95f, 0.3f, 14.0f);
    } else if (vfxKind == "hunter_call_pet") {
        // Beast call summoning sigil: emerald-nature & cyan spirit ring with rising spirit motes
        Color4 col{0.32f, 0.98f, 0.58f, 0.95f};
        rings_.push_back({worldPos, 0.3f, radius * 1.2f, col, 0.0f, 1.0f});
        rings_.push_back({worldPos, 0.2f, radius * 0.75f, {0.45f, 0.92f, 1.0f, 0.92f}, 0.0f, 0.85f});
        addBeamPillar(beams_, worldPos, radius * 0.55f, radius * 0.12f, 5.2f, {0.4f, 0.95f, 0.62f, 0.65f}, 0.85f);
        addRisingColumnParticles(particles_, seed_, worldPos, 32, radius * 0.6f, 5.2f, col, 2.5f, 5.5f, 0.7f, 1.2f, {0.2f, 0.24f, 0.2f});
    } else if (vfxKind == "hunter_bestial_wrath") {
        // Bestial Wrath: crimson-rage shockwave + golden beast-eye flare + upward fury embers
        Color4 crimson{1.0f, 0.22f, 0.12f, 0.96f};
        rings_.push_back({worldPos, 0.35f, radius * 1.4f, crimson, 0.0f, 0.75f});
        rings_.push_back({worldPos, 0.2f, radius * 0.9f, {1.0f, 0.78f, 0.26f, 0.95f}, 0.0f, 0.5f});
        addBeamPillar(beams_, worldPos, radius * 0.4f, 0.08f, 6.0f, {1.0f, 0.36f, 0.14f, 0.8f}, 0.7f);
        addRisingColumnParticles(particles_, seed_, worldPos, 36, radius * 0.75f, 6.0f, crimson, 3.0f, 7.0f, 0.6f, 1.1f, {0.28f, 0.2f, 0.16f});
    } else if (vfxKind == "hunter_disengage") {
        // Disengage leap: emerald wind cyclone rings + swirling wind-blade motes
        Color4 wind{0.45f, 1.0f, 0.72f, 0.94f};
        for (int k = 0; k < 3; ++k) {
            rings_.push_back({worldPos, 0.25f + k * 0.25f, radius * (1.15f - k * 0.12f), wind, 0.0f, 0.45f + k * 0.12f});
        }
        addBeamPillar(beams_, worldPos, radius * 0.6f, radius * 0.25f, 2.6f, {0.5f, 1.0f, 0.78f, 0.38f}, 0.45f);
        addRadialParticles(*this, particles_, seed_, worldPos, 28, wind, 4.5f, 9.5f, 2.2f, -2.0f,
                           {0.2f, 0.16f, 0.16f}, {0.03f, 0.03f, 0.03f}, 0.45f, 0.8f, radius * 0.3f, 22.0f);

    } else if (vfxKind == "melee_crit_spark" || vfxKind == "melee_heavy_spark") {
        // Crisp metallic impact sparks + tight bright shockwave ring for melee crits & heavy blows
        const bool isCrit = (vfxKind == "melee_crit_spark");
        const Color4 coreCol = isCrit ? Color4{1.0f, 0.96f, 0.72f, 0.98f} : Color4{1.0f, 0.76f, 0.36f, 0.94f};
        const Color4 emberCol = isCrit ? Color4{1.0f, 0.68f, 0.18f, 0.96f} : Color4{0.98f, 0.48f, 0.14f, 0.90f};
        addRingBurst(rings_, worldPos, 0.18f, std::max(0.85f, radius), coreCol, isCrit ? 0.19f : 0.16f);
        addRadialParticles(*this, particles_, seed_, worldPos, isCrit ? 12 : 8, coreCol,
                           3.6f, isCrit ? 7.8f : 6.0f, 2.4f, -12.5f,
                           {0.08f, 0.24f, 0.08f}, {0.015f, 0.04f, 0.015f},
                           0.16f, isCrit ? 0.32f : 0.26f, 0.12f, 18.0f, true);
        addRadialParticles(*this, particles_, seed_, worldPos, isCrit ? 6 : 4, emberCol,
                           2.2f, 5.2f, 1.6f, -10.0f,
                           {0.10f, 0.10f, 0.10f}, {0.02f, 0.02f, 0.02f},
                           0.20f, 0.38f, 0.10f, 14.0f, true);

    } else {
        // Generic burst (holy_light, enchant, craft, level_up, death, thunder_clap)
        Color4 col = (vfxKind == "holy_light" || vfxKind == "level_up" || vfxKind == "craft")
                     ? Color4{1.0f, 0.88f, 0.32f, 0.95f}
                     : (vfxKind == "death" ? Color4{0.95f, 0.22f, 0.20f, 0.95f} : baseCol);
        rings_.push_back({worldPos, 0.4f, radius, col, 0.0f, 0.65f});
        if (vfxKind == "holy_light" || vfxKind == "level_up" || vfxKind == "enchant") {
            beams_.push_back({worldPos, 0.75f, 0.10f, 5.2f, col, 0.0f, 0.65f});
        }
        for (int i = 0; i < 12; ++i) {
            float ang = (2.0f * kPi * i) / 12.0f;
            particles_.push_back({
                worldPos + Vec3{0.0f, 0.3f, 0.0f},
                {std::cos(ang) * 2.2f, 2.5f + nextRand01() * 2.0f, std::sin(ang) * 2.2f},
                -5.5f, ang, 5.0f,
                {0.18f, 0.18f, 0.18f}, {0.03f, 0.03f, 0.03f},
                col, 0.0f, 0.6f
            });
        }
    }

    // Cap particle pool cleanly
    if (particles_.size() > 600) {
        particles_.erase(particles_.begin(), particles_.begin() + (particles_.size() - 600));
    }
}

void SpellVfxSystem::update(float dt) {
    for (std::size_t i = 0; i < particles_.size(); ) {
        auto& p = particles_[i];
        p.age += dt;
        if (p.age >= p.lifetime) {
            p = particles_.back();
            particles_.pop_back();
        } else {
            p.vel.y += p.gravity * dt;
            p.pos = p.pos + p.vel * dt;
            p.yaw += p.spinSpeed * dt;
            ++i;
        }
    }
    for (std::size_t i = 0; i < beams_.size(); ) {
        beams_[i].age += dt;
        if (beams_[i].age >= beams_[i].lifetime) {
            beams_[i] = beams_.back();
            beams_.pop_back();
        } else {
            ++i;
        }
    }
    for (std::size_t i = 0; i < rings_.size(); ) {
        rings_[i].age += dt;
        if (rings_[i].age >= rings_[i].lifetime) {
            rings_[i] = rings_.back();
            rings_.pop_back();
        } else {
            ++i;
        }
    }
    for (std::size_t i = 0; i < slashArcs_.size(); ) {
        slashArcs_[i].age += dt;
        if (slashArcs_[i].age >= slashArcs_[i].lifetime) {
            slashArcs_[i] = slashArcs_.back();
            slashArcs_.pop_back();
        } else {
            ++i;
        }
    }
}

} // namespace wce
