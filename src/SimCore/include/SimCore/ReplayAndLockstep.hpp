#pragma once

#include "SimCore/SimWorld.hpp"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace wce {

// Binary .wrep Replay Archive (save/load deterministic ReplayLog + verify checkpoints)
class ReplayFile {
public:
    static constexpr uint32_t kMagic = 0x50455257u; // "WREP"
    static constexpr uint32_t kVersion = 1;

    static std::vector<uint8_t> Serialize(const ReplayLog& log, const std::string& mapName);
    static bool Deserialize(std::span<const uint8_t> bytes, ReplayLog& outLog, std::string* outMapName = nullptr);

    static bool SaveToFile(const std::filesystem::path& path, const ReplayLog& log, const std::string& mapName, std::string* outError = nullptr);
    static bool LoadFromFile(const std::filesystem::path& path, ReplayLog& outLog, std::string* outMapName = nullptr, std::string* outError = nullptr);
};

// Warcraft III-style Deterministic Lockstep Turn Packet & Multiplayer Session
struct LockstepTurnPacket {
    uint64_t turnId = 0;
    int32_t playerId = 1;
    uint64_t worldStateHash = 0;
    std::vector<SimCommand> commands;

    std::vector<uint8_t> serialize() const;
    bool deserialize(std::span<const uint8_t> bytes);
};

struct LockstepDesyncInfo {
    bool detected = false;
    uint64_t turnId = 0;
    int32_t peerA = 0;
    uint64_t hashA = 0;
    int32_t peerB = 0;
    uint64_t hashB = 0;
};

struct LockstepRemotePeer {
    std::string ip;
    uint16_t port = 0;
};

class LockstepSession {
public:
    // v49: LAN lockstep supports up to 6 players (3v3 PvP arena / 6-player co-op: 1 host + up to 5 remote peers).
    static constexpr int32_t kMaxParticipants = 6;
    static constexpr std::size_t kMaxRemotePeers = static_cast<std::size_t>(kMaxParticipants - 1);

    explicit LockstepSession(int32_t localPlayerId = 1, std::vector<int32_t> participantIds = {1, 2}, uint32_t turnLengthTicks = 3);
    ~LockstepSession();

    // Optional real UDP socket binding for LAN/Internet peer sync (returns false if bind fails).
    // remoteIp/remotePort is an optional first remote peer; bindUdp() clears any previously added peers.
    bool bindUdp(uint16_t localPort, const std::string& remoteIp = "", uint16_t remotePort = 0);
    // P1: register an additional remote peer endpoint (up to 4 peers for a 5-player session).
    // Local turn packets are broadcast to every registered peer and retransmitted until the turn completes.
    void addRemotePeer(const std::string& ip, uint16_t port);
    void clearRemotePeers();
    std::size_t remotePeerCount() const noexcept { return remotes_.size(); }
    void closeUdp();
    void pollUdpReceive();

    // Queue a local player command (scheduled for execution at turn + 1 boundary)
    void queueLocalCommand(SimCommand cmd);

    // Build and broadcast local packet for the current turn, storing it in local turn buffer
    LockstepTurnPacket commitLocalTurn(uint64_t localWorldHash);

    // Feed a packet received from another peer (via UDP or in-memory loopback)
    void receivePeerPacket(const LockstepTurnPacket& pkt);

    // Returns true when ALL participants have submitted packets for `turnId`
    bool isTurnReady(uint64_t turnId) const;

    // Diagnostics for multiplayer lobby: peers that have not yet submitted the current turn,
    // and milliseconds elapsed waiting since local commit of the current turn.
    std::vector<int32_t> missingPeersForCurrentTurn() const;
    uint64_t turnWaitElapsedMs() const;

    // Verifies stateHash across all peers and pushes sorted deterministic commands into SimWorld,
    // advancing `turnLengthTicks` ticks. Returns false if turn not ready or desync detected!
    bool executeReadyTurn(SimWorld& sim);

    uint64_t currentTurn() const noexcept { return currentTurn_; }
    uint32_t turnLengthTicks() const noexcept { return turnLengthTicks_; }
    const LockstepDesyncInfo& desyncInfo() const noexcept { return desync_; }
    const std::vector<int32_t>& participants() const noexcept { return participants_; }

private:
    int32_t localPlayerId_ = 1;
    std::vector<int32_t> participants_;
    uint32_t turnLengthTicks_ = 3;
    uint64_t currentTurn_ = 0;

    std::vector<SimCommand> stagedLocalCmds_;
    std::unordered_map<uint64_t, std::unordered_map<int32_t, LockstepTurnPacket>> turnBuffer_;
    LockstepDesyncInfo desync_;

    uintptr_t udpSocket_ = static_cast<uintptr_t>(-1);
    std::vector<LockstepRemotePeer> remotes_;
    // P1: last committed local packet — re-sent from pollUdpReceive() while the turn is incomplete
    // (cheap UDP loss recovery; duplicate packets are idempotent by (turnId, playerId) keying).
    LockstepTurnPacket lastLocalPacket_;
    bool hasLastLocalPacket_ = false;
    uint64_t lastResendTickMs_ = 0;
    uint64_t currentTurnCommitMs_ = 0;
};

} // namespace wce
