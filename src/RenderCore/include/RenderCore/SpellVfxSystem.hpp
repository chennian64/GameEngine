#pragma once

#include "CoreBase/Math.hpp"
#include "ObjectDB/ObjectTypes.hpp"

#include <string_view>
#include <vector>

namespace wce {

struct VfxParticle {
    Vec3 pos;
    Vec3 vel;
    float gravity = -4.0f;
    float yaw = 0.0f;
    float spinSpeed = 3.0f;
    Vec3 startScale{0.18f, 0.18f, 0.18f};
    Vec3 endScale{0.02f, 0.02f, 0.02f};
    Color4 color{1.0f, 1.0f, 1.0f, 1.0f};
    float age = 0.0f;
    float lifetime = 0.8f;
    bool isMeleeSpark = false;
};

struct VfxBeam {
    Vec3 pos;
    float startRadius = 0.4f;
    float endRadius = 0.05f;
    float height = 4.5f;
    Color4 color{0.5f, 0.8f, 1.0f, 0.85f};
    float age = 0.0f;
    float lifetime = 0.65f;
};

struct VfxShockRing {
    Vec3 pos;
    float startRadius = 0.4f;
    float endRadius = 3.5f;
    Color4 color{0.4f, 0.85f, 1.0f, 0.9f};
    float age = 0.0f;
    float lifetime = 0.7f;
};

struct VfxSlashArc {
    Vec3 pos;
    float yaw = 0.0f;
    float tiltZ = 0.24f;
    float sweepDir = 1.0f;
    float startAngle = -0.68f;
    float endAngle = 0.56f;
    float radius = 1.85f;
    Color4 color{1.0f, 0.94f, 0.72f, 0.95f};
    float age = 0.0f;
    float lifetime = 0.22f;
    bool isCrit = false;
    bool isHeavy = false;
};

// Independent 3D Spell Visual Effects System (Multi-layered Particles, Pillars, Slash Arcs & Shockwave Rings)
class SpellVfxSystem {
public:
    void spawn(std::string_view vfxKind, Vec3 worldPos, DamageSchool school, float radius = 3.0f);
    // Tinted burst variant (Proc trigger sheen bursts carry the enchant/rune's own glowColor).
    void spawnColoredBurst(std::string_view vfxKind, Vec3 worldPos, Color4 color, float radius = 2.2f);
    void spawnSlashArc(Vec3 origin, float yaw, float radius, Color4 color,
                       bool isCrit = false, bool isHeavy = false, std::string_view style = {});
    void update(float dt);
    void clear();

    const std::vector<VfxParticle>& particles() const noexcept { return particles_; }
    const std::vector<VfxBeam>& beams() const noexcept { return beams_; }
    const std::vector<VfxShockRing>& rings() const noexcept { return rings_; }
    const std::vector<VfxSlashArc>& slashArcs() const noexcept { return slashArcs_; }

private:
    float nextRand01() noexcept;

    uint32_t seed_ = 0x13579BDFu;
    bool slashFlip_ = false;
    std::vector<VfxParticle> particles_;
    std::vector<VfxBeam> beams_;
    std::vector<VfxShockRing> rings_;
    std::vector<VfxSlashArc> slashArcs_;
};

} // namespace wce
