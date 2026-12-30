#include "SimCore/ReplayAndLockstep.hpp"
#include "CoreBase/BinaryStream.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#endif

namespace wce {

namespace {

void WriteCommand(BinaryWriter& w, const SimCommand& c) {
    w.write(c.tick);
    w.write(c.player);
    w.write<uint8_t>(static_cast<uint8_t>(c.kind));
    w.write<uint32_t>(static_cast<uint32_t>(c.units.size()));
    for (const auto& u : c.units) w.write<uint64_t>(u.pack());
    w.write(c.targetPos);
    w.writeString(c.protoOrAbilityId);
    w.write(c.level);
    w.write(c.slotIndex);
}

bool ReadCommand(BinaryReader& r, SimCommand& c) {
    uint8_t kind = 0;
    uint32_t uc = 0;
    if (!r.read(c.tick) || !r.read(c.player) || !r.read(kind) || !r.read(uc)) return false;
    c.kind = static_cast<SimCommandKind>(kind);
    c.units.clear();
    // Each unit handle is 8 bytes; refuse counts the remaining buffer cannot possibly hold.
    if (uc > r.remaining() / sizeof(uint64_t)) return false;
    c.units.reserve(uc);
    for (uint32_t i = 0; i < uc; ++i) {
        uint64_t packed = 0;
        if (!r.read(packed)) return false;
        c.units.push_back(EntityHandle::unpack(packed));
    }
    return r.read(c.targetPos) && r.readString(c.protoOrAbilityId) && r.read(c.level) && r.read(c.slotIndex);
}

#ifdef _WIN32
struct WsaInitGuard {
    WsaInitGuard() {
        WSADATA wd{};
        WSAStartup(MAKEWORD(2, 2), &wd);
    }
    ~WsaInitGuard() { WSACleanup(); }
};
void EnsureWsaStarted() {
    static WsaInitGuard guard;
}
#endif

} // namespace

// ---- ReplayFile (.wrep) ----
std::vector<uint8_t> ReplayFile::Serialize(const ReplayLog& log, const std::string& mapName) {
    BinaryWriter w;
    w.write<uint32_t>(kMagic);
    w.write<uint32_t>(kVersion);
    w.writeString(mapName);
    w.write(log.seed);
    w.write<uint32_t>(static_cast<uint32_t>(log.commands.size()));
    for (const auto& c : log.commands) WriteCommand(w, c);
    w.write<uint32_t>(static_cast<uint32_t>(log.checkpoints.size()));
    for (const auto& [tick, hash] : log.checkpoints) {
        w.write(tick);
        w.write(hash);
    }
    return w.takeBuffer();
}

bool ReplayFile::Deserialize(std::span<const uint8_t> bytes, ReplayLog& outLog, std::string* outMapName) {
    BinaryReader r(bytes);
    uint32_t magic = 0, ver = 0;
    std::string mapName;
    if (!r.read(magic) || magic != kMagic || !r.read(ver) || ver != kVersion) return false;
    if (!r.readString(mapName) || !r.read(outLog.seed)) return false;
    if (outMapName) *outMapName = std::move(mapName);

    uint32_t cmdCount = 0;
    if (!r.read(cmdCount)) return false;
    outLog.commands.clear();
    // A command is at least 20 bytes on the wire; reject impossible counts before reserving.
    if (cmdCount > r.remaining() / 20) return false;
    outLog.commands.reserve(cmdCount);
    for (uint32_t i = 0; i < cmdCount; ++i) {
        SimCommand c;
        if (!ReadCommand(r, c)) return false;
        outLog.commands.push_back(std::move(c));
    }

    uint32_t cpCount = 0;
    if (!r.read(cpCount)) return false;
    if (cpCount > r.remaining() / 16) return false;
    outLog.checkpoints.clear();
    outLog.checkpoints.reserve(cpCount);
    for (uint32_t i = 0; i < cpCount; ++i) {
        uint64_t t = 0, h = 0;
        if (!r.read(t) || !r.read(h)) return false;
        outLog.checkpoints.emplace_back(t, h);
    }
    return true;
}

bool ReplayFile::SaveToFile(const std::filesystem::path& path, const ReplayLog& log, const std::string& mapName, std::string* outError) {
    try {
        if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path());
        auto bytes = Serialize(log, mapName);
        std::ofstream ofs(path, std::ios::binary);
        if (!ofs) {
            if (outError) *outError = "无法写入录像文件: " + path.string();
            return false;
        }
        ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        return true;
    } catch (const std::exception& ex) {
        if (outError) *outError = ex.what();
        return false;
    }
}

bool ReplayFile::LoadFromFile(const std::filesystem::path& path, ReplayLog& outLog, std::string* outMapName, std::string* outError) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        if (outError) *outError = "无法打开录像文件: " + path.string();
        return false;
    }
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    if (!Deserialize(bytes, outLog, outMapName)) {
        if (outError) *outError = "录像文件格式校验失败";
        return false;
    }
    return true;
}

// ---- LockstepTurnPacket ----
std::vector<uint8_t> LockstepTurnPacket::serialize() const {
    BinaryWriter w;
    w.write<uint32_t>(0x504B4C57u); // "WLKP"
    w.write(turnId);
    w.write(playerId);
    w.write(worldStateHash);
    w.write<uint32_t>(static_cast<uint32_t>(commands.size()));
    for (const auto& c : commands) WriteCommand(w, c);
    return w.takeBuffer();
}

bool LockstepTurnPacket::deserialize(std::span<const uint8_t> bytes) {
    BinaryReader r(bytes);
    uint32_t magic = 0, cnt = 0;
    if (!r.read(magic) || magic != 0x504B4C57u) return false;
    if (!r.read(turnId) || !r.read(playerId) || !r.read(worldStateHash) || !r.read(cnt)) return false;
    commands.clear();
    // Each command needs at least 20 bytes on the wire; reject impossible counts before reserving.
    if (cnt > r.remaining() / 20) return false;
    commands.reserve(cnt);
    for (uint32_t i = 0; i < cnt; ++i) {
        SimCommand c;
        if (!ReadCommand(r, c)) return false;
        commands.push_back(std::move(c));
    }
    return true;
}

// ---- LockstepSession ----
#ifdef _WIN32
namespace {
void SendUdpBytes(SOCKET s, const std::vector<uint8_t>& bytes, const std::string& ip, uint16_t port) {
    if (ip.empty() || port == 0 || bytes.empty()) return;
    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_port = htons(port);
    if (inet_pton(AF_INET, ip.c_str(), &dst.sin_addr) != 1) return;
    sendto(s, reinterpret_cast<const char*>(bytes.data()), static_cast<int>(bytes.size()), 0,
           reinterpret_cast<const sockaddr*>(&dst), sizeof(dst));
}
} // namespace
#endif

LockstepSession::LockstepSession(int32_t localPlayerId, std::vector<int32_t> participantIds, uint32_t turnLengthTicks)
    : localPlayerId_(localPlayerId), participants_(std::move(participantIds)), turnLengthTicks_(std::max(1u, turnLengthTicks)) {
    std::sort(participants_.begin(), participants_.end());
    participants_.erase(std::unique(participants_.begin(), participants_.end()), participants_.end());
    // v49: lockstep 最多 6 人（3v3 PvP / 6 人联机：1 主机 + 5 远端），超出部分截断。
    if (static_cast<int32_t>(participants_.size()) > kMaxParticipants) {
        participants_.resize(static_cast<std::size_t>(kMaxParticipants));
    }
    if (participants_.empty()) participants_.push_back(localPlayerId_);
}

LockstepSession::~LockstepSession() {
    closeUdp();
}

bool LockstepSession::bindUdp(uint16_t localPort, const std::string& remoteIp, uint16_t remotePort) {
#ifdef _WIN32
    EnsureWsaStarted();
    closeUdp();
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return false;
    u_long nonBlock = 1;
    ioctlsocket(s, FIONBIO, &nonBlock);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(localPort);
    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        closesocket(s);
        return false;
    }
    udpSocket_ = static_cast<uintptr_t>(s);
    if (!remoteIp.empty() && remotePort != 0) addRemotePeer(remoteIp, remotePort);
    return true;
#else
    (void)localPort; (void)remoteIp; (void)remotePort;
    return false;
#endif
}

void LockstepSession::addRemotePeer(const std::string& ip, uint16_t port) {
    if (ip.empty() || port == 0) return;
    for (const auto& r : remotes_) {
        if (r.ip == ip && r.port == port) return;
    }
    if (remotes_.size() >= kMaxRemotePeers) return; // 6 人联机：除本地外最多 5 个远端地址
    remotes_.push_back({ip, port});
}

void LockstepSession::clearRemotePeers() {
    remotes_.clear();
}

void LockstepSession::closeUdp() {
#ifdef _WIN32
    if (udpSocket_ != static_cast<uintptr_t>(-1)) {
        closesocket(static_cast<SOCKET>(udpSocket_));
        udpSocket_ = static_cast<uintptr_t>(-1);
    }
#endif
    remotes_.clear();
    hasLastLocalPacket_ = false;
}

void LockstepSession::pollUdpReceive() {
#ifdef _WIN32
    if (udpSocket_ == static_cast<uintptr_t>(-1)) return;
    SOCKET s = static_cast<SOCKET>(udpSocket_);
    uint8_t buf[8192];
    // 6 人局每回合最多收到 5 个对端包（含少量重发），一次多排一点避免残留。
    for (int iter = 0; iter < 64; ++iter) {
        sockaddr_in from{};
        int fromLen = sizeof(from);
        int n = recvfrom(s, reinterpret_cast<char*>(buf), sizeof(buf), 0, reinterpret_cast<sockaddr*>(&from), &fromLen);
        if (n <= 0) break;
        LockstepTurnPacket pkt;
        if (pkt.deserialize(std::span<const uint8_t>(buf, static_cast<std::size_t>(n)))) {
            receivePeerPacket(pkt);
        }
    }
    // P1: UDP 丢包兜底 —— 当前回合还没集齐所有玩家包时，每 ~150ms 向所有对端重发上一份本地包。
    if (hasLastLocalPacket_ && lastLocalPacket_.turnId == currentTurn_ && !isTurnReady(currentTurn_) && !remotes_.empty()) {
        const uint64_t nowMs = GetTickCount64();
        if (nowMs - lastResendTickMs_ >= 150) {
            lastResendTickMs_ = nowMs;
            auto bytes = lastLocalPacket_.serialize();
            for (const auto& r : remotes_) SendUdpBytes(s, bytes, r.ip, r.port);
        }
    }
#endif
}

void LockstepSession::queueLocalCommand(SimCommand cmd) {
    cmd.player = localPlayerId_;
    stagedLocalCmds_.push_back(std::move(cmd));
}

LockstepTurnPacket LockstepSession::commitLocalTurn(uint64_t localWorldHash) {
    LockstepTurnPacket pkt;
    pkt.turnId = currentTurn_;
    pkt.playerId = localPlayerId_;
    pkt.worldStateHash = localWorldHash;
    pkt.commands = std::move(stagedLocalCmds_);
    stagedLocalCmds_.clear();
    turnBuffer_[pkt.turnId][localPlayerId_] = pkt;
    lastLocalPacket_ = pkt;
    hasLastLocalPacket_ = true;

#ifdef _WIN32
    const uint64_t nowMs = GetTickCount64();
    lastResendTickMs_ = nowMs;
    currentTurnCommitMs_ = nowMs;
    if (udpSocket_ != static_cast<uintptr_t>(-1) && !remotes_.empty()) {
        auto bytes = pkt.serialize();
        for (const auto& r : remotes_) SendUdpBytes(static_cast<SOCKET>(udpSocket_), bytes, r.ip, r.port);
    }
#endif
    return pkt;
}

void LockstepSession::receivePeerPacket(const LockstepTurnPacket& pkt) {
    // P1: drop echoes of our own packets, non-participants and far-future turns (bounded buffer).
    if (pkt.playerId == localPlayerId_) return;
    if (!participants_.empty() && std::find(participants_.begin(), participants_.end(), pkt.playerId) == participants_.end()) return;
    if (pkt.turnId < currentTurn_ || pkt.turnId > currentTurn_ + 64) return;
    turnBuffer_[pkt.turnId][pkt.playerId] = pkt;
}

bool LockstepSession::isTurnReady(uint64_t turnId) const {
    auto it = turnBuffer_.find(turnId);
    if (it == turnBuffer_.end()) return false;
    for (int32_t pid : participants_) {
        if (!it->second.contains(pid)) return false;
    }
    return true;
}

std::vector<int32_t> LockstepSession::missingPeersForCurrentTurn() const {
    std::vector<int32_t> missing;
    auto it = turnBuffer_.find(currentTurn_);
    for (int32_t pid : participants_) {
        if (it == turnBuffer_.end() || !it->second.contains(pid)) {
            missing.push_back(pid);
        }
    }
    return missing;
}

uint64_t LockstepSession::turnWaitElapsedMs() const {
#ifdef _WIN32
    if (!hasLastLocalPacket_ || lastLocalPacket_.turnId != currentTurn_ || isTurnReady(currentTurn_) || currentTurnCommitMs_ == 0) {
        return 0;
    }
    const uint64_t nowMs = GetTickCount64();
    return (nowMs >= currentTurnCommitMs_) ? (nowMs - currentTurnCommitMs_) : 0;
#else
    return 0;
#endif
}

bool LockstepSession::executeReadyTurn(SimWorld& sim) {
    if (!isTurnReady(currentTurn_)) return false;
    // Hard lockstep enforcement: multiplayer sessions always disable single-player debug cheats.
    sim.setMultiplayerSession(true);
    const auto& packets = turnBuffer_[currentTurn_];

    // 1. Cross-check worldStateHash across all peers to catch any lockstep desync immediately!
    int32_t firstPeer = participants_.front();
    uint64_t expectedHash = packets.at(firstPeer).worldStateHash;
    for (int32_t pid : participants_) {
        uint64_t h = packets.at(pid).worldStateHash;
        if (h != expectedHash) {
            desync_ = {true, currentTurn_, firstPeer, expectedHash, pid, h};
            return false;
        }
    }

    // 2. Enqueue all peer commands in strict deterministic player-ID order!
    const uint64_t execTick = sim.currentTick();
    for (int32_t pid : participants_) {
        for (SimCommand cmd : packets.at(pid).commands) {
            cmd.tick = execTick;
            sim.enqueueCommand(std::move(cmd));
        }
    }

    // 3. Advance exact turnLengthTicks fixed simulation ticks
    bool completed = true;
    for (uint32_t t = 0; t < turnLengthTicks_; ++t) {
        if (!sim.stepTick()) { completed = false; break; }
    }
    if (!completed) return false; // paused mid-turn: keep the turn buffered for a later commit

    turnBuffer_.erase(currentTurn_);
    currentTurnCommitMs_ = 0;
    ++currentTurn_;
    return true;
}

} // namespace wce
