#include "RenderCore/HdArtPack.hpp"
#include "CoreBase/Logger.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#endif

namespace wce {

using json = nlohmann::json;

namespace {

Quat NormalizeQuat(Quat q) noexcept {
    float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (l < 1e-6f) return {0.0f, 0.0f, 0.0f, 1.0f};
    return {q.x / l, q.y / l, q.z / l, q.w / l};
}

Quat QuatMul(Quat a, Quat b) noexcept {
    return {
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z
    };
}

// Matches gltf_kit.py quat_from_euler(rx, ry, rz) = qy * (qx * qz).
Quat QuatFromEulerYXZ(float rx, float ry, float rz) noexcept {
    const float hx = rx * 0.5f, hy = ry * 0.5f, hz = rz * 0.5f;
    const Quat qx{std::sin(hx), 0.0f, 0.0f, std::cos(hx)};
    const Quat qy{0.0f, std::sin(hy), 0.0f, std::cos(hy)};
    const Quat qz{0.0f, 0.0f, std::sin(hz), std::cos(hz)};
    return NormalizeQuat(QuatMul(qy, QuatMul(qx, qz)));
}

Quat SlerpQuat(Quat a, Quat b, float t) noexcept {
    float dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (dot < 0.0f) {
        dot = -dot;
        b = {-b.x, -b.y, -b.z, -b.w};
    }
    if (dot > 0.9995f) {
        return NormalizeQuat({
            a.x + (b.x - a.x) * t,
            a.y + (b.y - a.y) * t,
            a.z + (b.z - a.z) * t,
            a.w + (b.w - a.w) * t
        });
    }
    float theta0 = std::acos(std::clamp(dot, -1.0f, 1.0f));
    float theta = theta0 * t;
    float sinT0 = std::sin(theta0);
    float s0 = std::cos(theta) - dot * std::sin(theta) / sinT0;
    float s1 = std::sin(theta) / sinT0;
    return NormalizeQuat({
        a.x * s0 + b.x * s1,
        a.y * s0 + b.y * s1,
        a.z * s0 + b.z * s1,
        a.w * s0 + b.w * s1
    });
}

Mat4 ComposeTrs(Vec3 t, Quat q, Vec3 s) noexcept {
    q = NormalizeQuat(q);
    float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
    float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;

    Mat4 r = Mat4::identity();
    r.m[0]  = (1.0f - 2.0f * (yy + zz)) * s.x;
    r.m[1]  = (2.0f * (xy + wz)) * s.x;
    r.m[2]  = (2.0f * (xz - wy)) * s.x;

    r.m[4]  = (2.0f * (xy - wz)) * s.y;
    r.m[5]  = (1.0f - 2.0f * (xx + zz)) * s.y;
    r.m[6]  = (2.0f * (yz + wx)) * s.y;

    r.m[8]  = (2.0f * (xz + wy)) * s.z;
    r.m[9]  = (2.0f * (yz - wx)) * s.z;
    r.m[10] = (1.0f - 2.0f * (xx + yy)) * s.z;

    r.m[12] = t.x;
    r.m[13] = t.y;
    r.m[14] = t.z;
    return r;
}

const char* AnimStateToClipName(AnimState s) noexcept {
    switch (s) {
        case AnimState::Idle:   return "Idle";
        case AnimState::Move:   return "Move";
        case AnimState::Attack: return "Attack";
        case AnimState::Cast:   return "Cast";
        case AnimState::Dead:   return "Dead";
        case AnimState::AttackCrit: return "Attack_Crit";
        case AnimState::Jump: return "Jump";
        case AnimState::Fall: return "Fall";
        case AnimState::Land: return "Land";
        case AnimState::Strafe_L: return "Strafe_L";
        case AnimState::Strafe_R: return "Strafe_R";
        case AnimState::Backpedal: return "Backpedal";
    }
    return "Idle";
}

} // namespace

#ifdef _WIN32
namespace {
struct ThreadLocalWicFactory {
    IWICImagingFactory* factory = nullptr;
    bool didInit = false;

    ThreadLocalWicFactory() {
        HRESULT hrInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        didInit = (hrInit == S_OK || hrInit == S_FALSE);
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&factory)))) {
            factory = nullptr;
        }
    }
    ~ThreadLocalWicFactory() {
        if (factory) { factory->Release(); factory = nullptr; }
        if (didInit) CoUninitialize();
    }
};
} // namespace
#endif

bool HdArtPack::DecodeImageFromMemory(std::span<const uint8_t> bytes, RgbaImage& outImg) {
    outImg = RgbaImage{};
    if (bytes.empty()) return false;

#ifdef _WIN32
    thread_local ThreadLocalWicFactory tlsWic;
    IWICImagingFactory* factory = tlsWic.factory;
    if (!factory) return false;

    bool ok = false;
    IWICStream* stream = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* converter = nullptr;

    if (SUCCEEDED(factory->CreateStream(&stream)) && stream &&
        SUCCEEDED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()), static_cast<DWORD>(bytes.size()))) &&
        SUCCEEDED(factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) && decoder &&
        SUCCEEDED(decoder->GetFrame(0, &frame)) && frame &&
        SUCCEEDED(factory->CreateFormatConverter(&converter)) && converter &&
        SUCCEEDED(converter->Initialize(frame, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone,
                                        nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        UINT w = 0, h = 0;
        if (SUCCEEDED(converter->GetSize(&w, &h)) && w > 0 && h > 0) {
            outImg.width = static_cast<int32_t>(w);
            outImg.height = static_cast<int32_t>(h);
            outImg.pixels.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u);
            UINT stride = w * 4u;
            if (SUCCEEDED(converter->CopyPixels(nullptr, stride, static_cast<UINT>(outImg.pixels.size()), outImg.pixels.data()))) {
                ok = true;
            }
        }
    }

    if (converter) converter->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    if (stream) stream->Release();
    return ok;
#else
    (void)bytes;
    return false;
#endif
}

namespace {

// Field-level nlohmann::json access throws (type_error / out_of_range) on malformed assets; keep the
// whole parse inside one guard so a corrupt GLB fails the load instead of terminating the process.
bool ParseGlbImpl(std::string_view id, std::string_view virtualPath,
                  std::span<const uint8_t> raw, SkinnedGlbData& outModel,
                  std::string* outError) {
    if (raw.size() < 20) {
        if (outError) *outError = "GLB 字节长度不足";
        return false;
    }
    uint32_t magic = 0;
    std::memcpy(&magic, raw.data(), 4);
    if (magic != 0x46546C67u) {
        if (outError) *outError = "非法 GLB 魔数";
        return false;
    }

    json doc;
    std::span<const uint8_t> binChunk;
    std::size_t off = 12;
    while (off + 8 <= raw.size()) {
        uint32_t chunkLen = 0, chunkType = 0;
        std::memcpy(&chunkLen, raw.data() + off, 4);
        std::memcpy(&chunkType, raw.data() + off + 4, 4);
        off += 8;
        if (off + chunkLen > raw.size()) break;
        if (chunkType == 0x4E4F534Au) {
            // A malformed JSON chunk must fail the load, not terminate the process via an
            // uncaught nlohmann::json exception.
            try {
                doc = json::parse(raw.data() + off, raw.data() + off + chunkLen);
            } catch (const std::exception& ex) {
                if (outError) *outError = std::string("GLB JSON 解析失败: ") + ex.what();
                return false;
            }
        } else if (chunkType == 0x004E4942u) {
            binChunk = raw.subspan(off, chunkLen);
        }
        off += chunkLen;
    }

    if (binChunk.empty() || !doc.contains("meshes") || doc["meshes"].empty() ||
        !doc.contains("accessors") || !doc.contains("bufferViews")) {
        if (outError) *outError = "GLB 缺少核心 meshes / bufferViews / BIN 数据";
        return false;
    }

    auto getBufferViewSpan = [&](int bvIdx) -> std::span<const uint8_t> {
        if (bvIdx < 0 || bvIdx >= static_cast<int>(doc["bufferViews"].size())) return {};
        const auto& bv = doc["bufferViews"][static_cast<std::size_t>(bvIdx)];
        std::size_t bo = bv.value("byteOffset", 0u);
        std::size_t bl = bv.value("byteLength", 0u);
        if (bo + bl > binChunk.size()) return {};
        return binChunk.subspan(bo, bl);
    };

    struct AccView {
        const uint8_t* ptr = nullptr;
        std::size_t count = 0;
        int compType = 5126;
        std::size_t comps = 1;
        std::size_t stride = 4;
    };

    auto getAccessor = [&](int accIdx, AccView& out) -> bool {
        if (accIdx < 0 || accIdx >= static_cast<int>(doc["accessors"].size())) return false;
        const auto& acc = doc["accessors"][static_cast<std::size_t>(accIdx)];
        int bvIdx = acc.value("bufferView", -1);
        auto bvSpan = getBufferViewSpan(bvIdx);
        if (bvSpan.empty()) return false;
        const auto& bv = doc["bufferViews"][static_cast<std::size_t>(bvIdx)];
        std::size_t accOff = acc.value("byteOffset", 0u);
        out.count = acc.value("count", 0u);
        out.compType = acc.value("componentType", 5126);
        std::string tStr = acc.value("type", "SCALAR");
        if (tStr != "SCALAR" && tStr != "VEC2" && tStr != "VEC3" && tStr != "VEC4" && tStr != "MAT4") return false;
        out.comps = (tStr == "VEC2") ? 2 : (tStr == "VEC3") ? 3 : (tStr == "VEC4") ? 4 : (tStr == "MAT4") ? 16 : 1;
        std::size_t cb = 0;
        switch (out.compType) {
            case 5120: case 5121: cb = 1; break;
            case 5122: case 5123: cb = 2; break;
            case 5125: case 5126: cb = 4; break;
            default: return false; // Unknown componentType: the per-vertex memcpy size would be wrong.
        }
        out.stride = bv.value("byteStride", out.comps * cb);
        const std::size_t elemSize = out.comps * cb;
        if (out.stride < elemSize) return false;
        if (accOff > bvSpan.size()) return false;
        if (out.count > 0) {
            // Division instead of multiplication keeps the bounds check overflow-free.
            const std::size_t avail = bvSpan.size() - accOff;
            if (avail < elemSize) return false;
            if ((out.count - 1) > (avail - elemSize) / out.stride) return false;
        }
        out.ptr = bvSpan.data() + accOff;
        return true;
    };

    outModel = SkinnedGlbData{};
    outModel.id = std::string(id);
    outModel.virtualPath = std::string(virtualPath);

    // 1. Parse vertices & indices from primitive 0
    if (!doc["meshes"][0].contains("primitives") || doc["meshes"][0]["primitives"].empty()) {
        if (outError) *outError = "GLB mesh 缺少 primitives";
        return false;
    }
    const auto& prim = doc["meshes"][0]["primitives"][0];
    const auto& attrs = prim.at("attributes");

    AccView posV, normV, uvV, colV, jntV, wgtV;
    if (!attrs.contains("POSITION") || !getAccessor(attrs["POSITION"].get<int>(), posV)) {
        if (outError) *outError = "GLB 缺少 POSITION 属性";
        return false;
    }
    bool hasNorm = attrs.contains("NORMAL") && getAccessor(attrs["NORMAL"].get<int>(), normV);
    bool hasUv   = attrs.contains("TEXCOORD_0") && getAccessor(attrs["TEXCOORD_0"].get<int>(), uvV);
    bool hasCol  = attrs.contains("COLOR_0") && getAccessor(attrs["COLOR_0"].get<int>(), colV);
    bool hasJnt  = attrs.contains("JOINTS_0") && getAccessor(attrs["JOINTS_0"].get<int>(), jntV);
    bool hasWgt  = attrs.contains("WEIGHTS_0") && getAccessor(attrs["WEIGHTS_0"].get<int>(), wgtV);

    outModel.vertices.resize(posV.count);
    for (std::size_t i = 0; i < posV.count; ++i) {
        auto& v = outModel.vertices[i];
        float p[3]{};
        std::memcpy(p, posV.ptr + i * posV.stride, 12);
        v.px = p[0]; v.py = p[1]; v.pz = p[2];

        if (hasNorm && i < normV.count) {
            float n[3]{};
            std::memcpy(n, normV.ptr + i * normV.stride, 12);
            v.nx = n[0]; v.ny = n[1]; v.nz = n[2];
        }
        if (hasUv && i < uvV.count) {
            float uv[2]{};
            std::memcpy(uv, uvV.ptr + i * uvV.stride, 8);
            v.u = uv[0]; v.v = uv[1];
        }
        if (hasCol && i < colV.count && colV.compType == 5126) {
            float c[4]{1, 1, 1, 1};
            std::memcpy(c, colV.ptr + i * colV.stride, std::min<std::size_t>(colV.comps, 4) * 4);
            v.r = c[0]; v.g = c[1]; v.b = c[2]; v.a = c[3];
        }
        if (hasJnt && i < jntV.count) {
            if (jntV.compType == 5123) {
                uint16_t j[4]{};
                std::memcpy(j, jntV.ptr + i * jntV.stride, 8);
                v.j0 = static_cast<float>(j[0]); v.j1 = static_cast<float>(j[1]);
                v.j2 = static_cast<float>(j[2]); v.j3 = static_cast<float>(j[3]);
            } else if (jntV.compType == 5121) {
                const uint8_t* j = jntV.ptr + i * jntV.stride;
                v.j0 = static_cast<float>(j[0]); v.j1 = static_cast<float>(j[1]);
                v.j2 = static_cast<float>(j[2]); v.j3 = static_cast<float>(j[3]);
            }
        }
        if (hasWgt && i < wgtV.count && wgtV.compType == 5126) {
            float w[4]{1, 0, 0, 0};
            std::memcpy(w, wgtV.ptr + i * wgtV.stride, 16);
            float sum = w[0] + w[1] + w[2] + w[3];
            if (sum > 1e-5f) {
                v.w0 = w[0] / sum; v.w1 = w[1] / sum; v.w2 = w[2] / sum; v.w3 = w[3] / sum;
            }
        }
    }

    if (!outModel.vertices.empty()) {
        float minY = 1e9f, maxY = -1e9f;
        for (const auto& v : outModel.vertices) {
            minY = std::min(minY, v.py);
            maxY = std::max(maxY, v.py);
        }
        if (maxY - minY >= 0.25f) {
            outModel.boundsMinY = minY;
            outModel.boundsMaxY = maxY;
        }
    }

    if (prim.contains("indices")) {
        AccView idxV;
        if (getAccessor(prim["indices"].get<int>(), idxV)) {
            outModel.indices.resize(idxV.count);
            for (std::size_t i = 0; i < idxV.count; ++i) {
                if (idxV.compType == 5123) {
                    uint16_t iv = 0; std::memcpy(&iv, idxV.ptr + i * idxV.stride, 2);
                    outModel.indices[i] = iv;
                } else if (idxV.compType == 5125) {
                    uint32_t iv = 0; std::memcpy(&iv, idxV.ptr + i * idxV.stride, 4);
                    outModel.indices[i] = iv;
                } else {
                    outModel.indices[i] = idxV.ptr[i * idxV.stride];
                }
            }
        }
    } else {
        outModel.indices.resize(outModel.vertices.size());
        for (std::size_t i = 0; i < outModel.vertices.size(); ++i) outModel.indices[i] = static_cast<uint32_t>(i);
    }

    // 2. Decode embedded PBR baseColorTexture & metallicRoughnessTexture PNGs
    if (doc.contains("images") && doc["images"].is_array()) {
        if (doc["images"].size() >= 1 && doc["images"][0].contains("bufferView")) {
            auto sp = getBufferViewSpan(doc["images"][0]["bufferView"].get<int>());
            if (!sp.empty()) HdArtPack::DecodeImageFromMemory(sp, outModel.baseColorImage);
        }
        if (doc["images"].size() >= 2 && doc["images"][1].contains("bufferView")) {
            auto sp = getBufferViewSpan(doc["images"][1]["bufferView"].get<int>());
            if (!sp.empty()) HdArtPack::DecodeImageFromMemory(sp, outModel.metalRoughImage);
        }
    }

    // 3. Parse Node hierarchy & Skin (joints + inverseBindMatrices)
    if (doc.contains("nodes") && doc["nodes"].is_array()) {
        outModel.nodes.resize(doc["nodes"].size());
        for (std::size_t ni = 0; ni < doc["nodes"].size(); ++ni) {
            const auto& nj = doc["nodes"][ni];
            auto& nd = outModel.nodes[ni];
            nd.name = nj.value("name", "node_" + std::to_string(ni));
            if (nj.contains("translation") && nj["translation"].size() == 3) {
                nd.restT = {nj["translation"][0].get<float>(), nj["translation"][1].get<float>(), nj["translation"][2].get<float>()};
            }
            if (nj.contains("rotation") && nj["rotation"].size() == 4) {
                nd.restR = {nj["rotation"][0].get<float>(), nj["rotation"][1].get<float>(),
                            nj["rotation"][2].get<float>(), nj["rotation"][3].get<float>()};
            }
            if (nj.contains("scale") && nj["scale"].size() == 3) {
                nd.restS = {nj["scale"][0].get<float>(), nj["scale"][1].get<float>(), nj["scale"][2].get<float>()};
            }
            if (nj.contains("children")) {
                for (int c : nj["children"]) {
                    if (c >= 0 && c < static_cast<int>(outModel.nodes.size())) {
                        nd.children.push_back(c);
                    }
                }
            }
        }
        for (std::size_t ni = 0; ni < outModel.nodes.size(); ++ni) {
            for (int c : outModel.nodes[ni].children) {
                outModel.nodes[static_cast<std::size_t>(c)].parent = static_cast<int32_t>(ni);
            }
        }
        for (std::size_t ni = 0; ni < outModel.nodes.size(); ++ni) {
            if (outModel.nodes[ni].parent < 0) outModel.rootNodes.push_back(static_cast<int32_t>(ni));
            const std::string& nm = outModel.nodes[ni].name;
            if (nm == "Hips") outModel.nodeHips = static_cast<int32_t>(ni);
            else if (nm == "Spine") outModel.nodeSpine = static_cast<int32_t>(ni);
            else if (nm == "Chest") outModel.nodeChest = static_cast<int32_t>(ni);
            else if (nm == "Hand_R") outModel.nodeHandR = static_cast<int32_t>(ni);
            else if (nm == "Hand_L") outModel.nodeHandL = static_cast<int32_t>(ni);
            else if (nm == "Arm_L") outModel.nodeArmL = static_cast<int32_t>(ni);
            else if (nm == "Arm_R") outModel.nodeArmR = static_cast<int32_t>(ni);
            else if (nm == "Forearm_L") outModel.nodeForearmL = static_cast<int32_t>(ni);
            else if (nm == "Forearm_R") outModel.nodeForearmR = static_cast<int32_t>(ni);
            else if (nm == "Thigh_L") outModel.nodeThighL = static_cast<int32_t>(ni);
            else if (nm == "Thigh_R") outModel.nodeThighR = static_cast<int32_t>(ni);
            else if (nm == "Shin_L") outModel.nodeShinL = static_cast<int32_t>(ni);
            else if (nm == "Shin_R") outModel.nodeShinR = static_cast<int32_t>(ni);
            else if (nm == "Foot_L") outModel.nodeFootL = static_cast<int32_t>(ni);
            else if (nm == "Foot_R") outModel.nodeFootR = static_cast<int32_t>(ni);
            else if (nm == "Toe_L") outModel.nodeToeL = static_cast<int32_t>(ni);
            else if (nm == "Toe_R") outModel.nodeToeR = static_cast<int32_t>(ni);
            else if (nm == "Cape_1") outModel.nodeCape1 = static_cast<int32_t>(ni);
            else if (nm == "Cape_2") outModel.nodeCape2 = static_cast<int32_t>(ni);
            else if (nm == "Cape_3") outModel.nodeCape3 = static_cast<int32_t>(ni);
        }
        // Cache rest-pose world Y of hips/feet/toes for ground-contact clamping and seated saddle alignment.
        if (outModel.nodeHips >= 0 || outModel.nodeFootL >= 0 || outModel.nodeFootR >= 0 ||
            outModel.nodeToeL >= 0 || outModel.nodeToeR >= 0) {
            std::vector<Mat4> restWorld(outModel.nodes.size(), Mat4::identity());
            auto evalRest = [&](auto&& self, int32_t ni, const Mat4& parentM) -> void {
                const auto& nd = outModel.nodes[static_cast<std::size_t>(ni)];
                restWorld[static_cast<std::size_t>(ni)] = parentM * ComposeTrs(nd.restT, nd.restR, nd.restS);
                for (int32_t c : nd.children) self(self, c, restWorld[static_cast<std::size_t>(ni)]);
            };
            for (int32_t r : outModel.rootNodes) evalRest(evalRest, r, Mat4::identity());
            if (outModel.nodeHips >= 0)  outModel.restHipsY  = restWorld[static_cast<std::size_t>(outModel.nodeHips)].m[13];
            if (outModel.nodeFootL >= 0) outModel.restFootLY = restWorld[static_cast<std::size_t>(outModel.nodeFootL)].m[13];
            if (outModel.nodeFootR >= 0) outModel.restFootRY = restWorld[static_cast<std::size_t>(outModel.nodeFootR)].m[13];
            if (outModel.nodeToeL >= 0)  outModel.restToeLY  = restWorld[static_cast<std::size_t>(outModel.nodeToeL)].m[13];
            if (outModel.nodeToeR >= 0)  outModel.restToeRY  = restWorld[static_cast<std::size_t>(outModel.nodeToeR)].m[13];
        }
    }

    if (doc.contains("skins") && !doc["skins"].empty()) {
        const auto& sk = doc["skins"][0];
        if (sk.contains("joints")) {
            for (int jn : sk["joints"]) {
                if (static_cast<int>(outModel.jointNodes.size()) < SkinnedGlbData::kMaxJoints) {
                    const int32_t jIdx = static_cast<int32_t>(outModel.jointNodes.size());
                    outModel.jointNodes.push_back(jn);
                    if (jn >= 0 && jn < static_cast<int>(outModel.nodes.size())) {
                        outModel.jointIndexByName[outModel.nodes[static_cast<std::size_t>(jn)].name] = jIdx;
                    }
                }
            }
        }
        outModel.inverseBindMatrices.assign(outModel.jointNodes.size(), Mat4::identity());
        if (sk.contains("inverseBindMatrices")) {
            AccView ibmV;
            if (getAccessor(sk["inverseBindMatrices"].get<int>(), ibmV)) {
                std::size_t n = std::min(ibmV.count, outModel.inverseBindMatrices.size());
                for (std::size_t i = 0; i < n; ++i) {
                    std::memcpy(outModel.inverseBindMatrices[i].m.data(), ibmV.ptr + i * ibmV.stride, 64);
                }
            }
        }
    }

    // 4. Parse all animation clips (Idle, Move, Attack, Cast, Dead)
    if (doc.contains("animations") && doc["animations"].is_array()) {
        for (const auto& aj : doc["animations"]) {
            GlbAnimClip clip;
            clip.name = aj.value("name", "Idle");
            clip.duration = 0.001f;
            if (!aj.contains("channels") || !aj.contains("samplers")) continue;
            const auto& samplers = aj["samplers"];
            for (const auto& chj : aj["channels"]) {
                int sIdx = chj.value("sampler", -1);
                if (sIdx < 0 || sIdx >= static_cast<int>(samplers.size())) continue;
                const auto& tgt = chj["target"];
                int tNode = tgt.value("node", -1);
                std::string pathStr = tgt.value("path", "");
                if (tNode < 0) continue;

                GlbAnimChannel ch;
                ch.targetNode = tNode;
                if (pathStr == "translation") ch.path = GlbAnimChannel::Path::Translation;
                else if (pathStr == "rotation") ch.path = GlbAnimChannel::Path::Rotation;
                else if (pathStr == "scale") ch.path = GlbAnimChannel::Path::Scale;
                else continue;

                AccView inV, outV;
                if (!getAccessor(samplers[static_cast<std::size_t>(sIdx)].value("input", -1), inV)) continue;
                if (!getAccessor(samplers[static_cast<std::size_t>(sIdx)].value("output", -1), outV)) continue;
                if (inV.count == 0 || inV.count != outV.count) continue;

                ch.times.resize(inV.count);
                for (std::size_t k = 0; k < inV.count; ++k) {
                    std::memcpy(&ch.times[k], inV.ptr + k * inV.stride, 4);
                }
                clip.duration = std::max(clip.duration, ch.times.back());

                std::size_t nComp = (ch.path == GlbAnimChannel::Path::Rotation) ? 4 : 3;
                ch.values.resize(outV.count * nComp);
                for (std::size_t k = 0; k < outV.count; ++k) {
                    std::memcpy(&ch.values[k * nComp], outV.ptr + k * outV.stride, nComp * 4);
                }
                clip.channels.push_back(std::move(ch));
            }
            outModel.clips[clip.name] = std::move(clip);
        }
    }

    return true;
}

} // namespace

bool HdArtPack::ParseGlbFromMemory(std::string_view id, std::string_view virtualPath,
                                   std::span<const uint8_t> raw, SkinnedGlbData& outModel,
                                   std::string* outError) {
    try {
        return ParseGlbImpl(id, virtualPath, raw, outModel, outError);
    } catch (const std::exception& ex) {
        if (outError) *outError = std::string("GLB 解析异常: ") + ex.what();
        return false;
    }
}

const GlbAnimClip* SkinnedGlbData::findClipFor(AnimState anim) const noexcept {
    if (!clipByStateReady_) {
        clipByState_.fill(nullptr);
        auto findRaw = [&](const char* name) -> const GlbAnimClip* {
            auto it = clips.find(name);
            return (it != clips.end()) ? &it->second : nullptr;
        };
        const GlbAnimClip* idleClip = findRaw("Idle");
        const GlbAnimClip* moveClip = findRaw("Move");
        const GlbAnimClip* atkClip  = findRaw("Attack");
        for (int i = 0; i < 12; ++i) {
            const AnimState st = static_cast<AnimState>(i);
            const GlbAnimClip* c = findRaw(AnimStateToClipName(st));
            if (!c) {
                if (st == AnimState::AttackCrit) c = atkClip;
                else if (st == AnimState::Jump || st == AnimState::Fall || st == AnimState::Land ||
                         st == AnimState::Strafe_L || st == AnimState::Strafe_R || st == AnimState::Backpedal) c = moveClip;
            }
            if (!c) c = idleClip;
            clipByState_[static_cast<std::size_t>(i)] = c;
        }
        clipByStateReady_ = true;
    }
    const int idx = static_cast<int>(anim);
    if (idx >= 0 && idx < 12) return clipByState_[static_cast<std::size_t>(idx)];
    return clipByState_[0];
}

namespace {

void SampleGlbLocalPose(const SkinnedGlbData& data, AnimState anim, float phaseSec,
                        std::vector<Vec3>& outT, std::vector<Quat>& outR, std::vector<Vec3>& outS) {
    const std::size_t n = data.nodes.size();
    outT.resize(n);
    outR.resize(n);
    outS.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        outT[i] = data.nodes[i].restT;
        outR[i] = data.nodes[i].restR;
        outS[i] = data.nodes[i].restS;
    }

    const GlbAnimClip* clip = data.findClipFor(anim);
    if (!clip || clip->duration <= 1e-4f) return;

    // One-shot states hold their final pose when fed time >= duration (or normalized progress in [0..1]).
    const bool oneShot = (anim == AnimState::Dead || anim == AnimState::Attack || anim == AnimState::AttackCrit ||
                          anim == AnimState::Jump || anim == AnimState::Land);
    const float t = oneShot ? std::clamp(phaseSec, 0.0f, clip->duration)
                            : std::fmod(std::max(0.0f, phaseSec), clip->duration);

    for (const auto& ch : clip->channels) {
        if (ch.targetNode < 0 || ch.targetNode >= static_cast<int32_t>(n) || ch.times.empty()) continue;
        std::size_t k1 = 0;
        if (t <= ch.times.front()) {
            k1 = 0;
        } else if (t >= ch.times.back()) {
            k1 = ch.times.size() - 1;
        } else {
            auto it = std::upper_bound(ch.times.begin(), ch.times.end(), t);
            k1 = static_cast<std::size_t>(std::distance(ch.times.begin(), it));
            if (k1 >= ch.times.size()) k1 = ch.times.size() - 1;
        }
        const std::size_t k0 = (k1 > 0) ? (k1 - 1) : 0;
        const float dt = ch.times[k1] - ch.times[k0];
        const float f = (dt > 1e-6f) ? std::clamp((t - ch.times[k0]) / dt, 0.0f, 1.0f) : 0.0f;

        const std::size_t ni = static_cast<std::size_t>(ch.targetNode);
        if (ch.path == GlbAnimChannel::Path::Translation) {
            Vec3 a{ch.values[k0 * 3 + 0], ch.values[k0 * 3 + 1], ch.values[k0 * 3 + 2]};
            Vec3 b{ch.values[k1 * 3 + 0], ch.values[k1 * 3 + 1], ch.values[k1 * 3 + 2]};
            outT[ni] = a * (1.0f - f) + b * f;
        } else if (ch.path == GlbAnimChannel::Path::Scale) {
            Vec3 a{ch.values[k0 * 3 + 0], ch.values[k0 * 3 + 1], ch.values[k0 * 3 + 2]};
            Vec3 b{ch.values[k1 * 3 + 0], ch.values[k1 * 3 + 1], ch.values[k1 * 3 + 2]};
            outS[ni] = a * (1.0f - f) + b * f;
        } else if (ch.path == GlbAnimChannel::Path::Rotation) {
            Quat a{ch.values[k0 * 4 + 0], ch.values[k0 * 4 + 1], ch.values[k0 * 4 + 2], ch.values[k0 * 4 + 3]};
            Quat b{ch.values[k1 * 4 + 0], ch.values[k1 * 4 + 1], ch.values[k1 * 4 + 2], ch.values[k1 * 4 + 3]};
            outR[ni] = SlerpQuat(a, b, f);
        }
    }
}

// Overrides local TRS of a humanoid rig into a seated straddle riding pose:
// - Pelvis sits flush on the saddle (local Y=0 = saddle surface) with gentle gallop rhythm when moving
// - Both thighs splay outward across the mount's barrel, knees bend down to the stirrups, and legs stay completely still
// - Upper torso leans slightly forward and arms hold the reins (unless an upper-body cast/attack overlay is active)
void ApplyMountedPose(const SkinnedGlbData& data,
                      const MountPoseParams& mp,
                      bool overrideUpperArms,
                      std::vector<Vec3>& localT,
                      std::vector<Quat>& localR) {
    if (!mp.enabled || data.nodeHips < 0 || data.nodeThighL < 0 || data.nodeThighR < 0) return;
    const std::size_t n = localR.size();
    auto setRot = [&](int32_t ni, float rx, float ry, float rz) {
        if (ni >= 0 && static_cast<std::size_t>(ni) < n) {
            localR[static_cast<std::size_t>(ni)] = QuatFromEulerYXZ(rx, ry, rz);
        }
    };

    const float clipDur = mp.isWolf ? 0.52f : 0.58f;
    const float w = 6.2831853f * (mp.gallopPhaseSec / clipDur);
    // Sync subtle vertical bounce with mount's gallop (__root_offset__ = abs(sin(w)) * 0.055)
    const float bobY = mp.moving ? (std::abs(std::sin(w)) * 0.048f) : (std::sin(mp.gallopPhaseSec * 2.2f) * 0.008f);
    const float pitchWave = mp.moving ? (std::cos(w) * 0.055f) : 0.0f;

    // Drop Hips from standing restHipsY (~0.98) down so seat underside rests directly on saddle (Y = 0)
    const std::size_t hi = static_cast<std::size_t>(data.nodeHips);
    if (hi < localT.size()) {
        localT[hi].x = 0.0f;
        localT[hi].y = 0.07f + bobY;
        localT[hi].z = -0.04f;
    }
    setRot(data.nodeHips, 0.05f + pitchWave * 0.30f, 0.0f, 0.0f);

    // Straddling legs: locked still (no walking cycle!), splayed over both flanks into stirrups
    const float splay = mp.isWolf ? 0.45f : 0.48f;
    setRot(data.nodeThighL, -0.76f, -0.14f, -splay);
    setRot(data.nodeThighR, -0.76f, +0.14f, +splay);
    setRot(data.nodeShinL,  +0.94f,  0.00f, +0.34f);
    setRot(data.nodeShinR,  +0.94f,  0.00f, -0.34f);
    setRot(data.nodeFootL,  -0.14f,  0.00f, +0.06f);
    setRot(data.nodeFootR,  -0.14f,  0.00f, -0.06f);

    // Upper body riding posture + reins grip when not overridden by casting/attack
    if (overrideUpperArms) {
        setRot(data.nodeSpine, (mp.moving ? 0.14f : 0.05f) + pitchWave * 0.45f, 0.0f, 0.0f);
        setRot(data.nodeChest, mp.moving ? 0.08f : 0.02f, 0.0f, 0.0f);
        setRot(data.nodeArmL, -0.52f + pitchWave * 0.35f, +0.14f, -0.10f);
        setRot(data.nodeArmR, -0.52f + pitchWave * 0.35f, -0.14f, +0.10f);
        setRot(data.nodeForearmL, -0.68f, +0.20f, 0.0f);
        setRot(data.nodeForearmR, -0.68f, -0.20f, 0.0f);
    }

    // Flow cape backward over horse's rump so it never clips into the saddle
    const float capeBase = mp.moving ? 0.72f : 0.40f;
    const float capeFlutter = mp.moving ? (std::sin(w) * 0.12f) : (std::sin(mp.gallopPhaseSec * 2.0f) * 0.04f);
    setRot(data.nodeCape1, capeBase + capeFlutter * 0.5f, 0.0f, 0.0f);
    setRot(data.nodeCape2, (mp.moving ? 0.32f : 0.20f) + capeFlutter, 0.0f, 0.0f);
    setRot(data.nodeCape3, (mp.moving ? 0.24f : 0.14f) - capeFlutter, 0.0f, 0.0f);
}

void FinalizeGlbSkinMatrices(const SkinnedGlbData& data,
                             const std::vector<Vec3>& localT,
                             const std::vector<Quat>& localR,
                             const std::vector<Vec3>& localS,
                             std::vector<Mat4>& worldM,
                             Mat4 outMats[SkinnedGlbData::kMaxJoints],
                             SkeletonSocketCache* outSockets = nullptr,
                             bool clampFeetToGround = true) {
    worldM.assign(data.nodes.size(), Mat4::identity());
    auto evalTree = [&](auto&& self, int32_t ni, const Mat4& parentM) -> void {
        Mat4 lm = ComposeTrs(localT[static_cast<std::size_t>(ni)],
                             localR[static_cast<std::size_t>(ni)],
                             localS[static_cast<std::size_t>(ni)]);
        worldM[static_cast<std::size_t>(ni)] = parentM * lm;
        for (int32_t c : data.nodes[static_cast<std::size_t>(ni)].children) {
            self(self, c, worldM[static_cast<std::size_t>(ni)]);
        }
    };
    for (int32_t r : data.rootNodes) evalTree(evalTree, r, Mat4::identity());

    // Prevent crouching / landing / impact-absorption poses from pushing boots & shins below the ground plane.
    if (clampFeetToGround &&
        (data.nodeFootL >= 0 || data.nodeFootR >= 0 || data.nodeToeL >= 0 || data.nodeToeR >= 0)) {
        float liftY = 0.0f;
        auto checkGround = [&](int32_t ni, float restY) {
            if (ni >= 0 && ni < static_cast<int32_t>(worldM.size())) {
                const float y = worldM[static_cast<std::size_t>(ni)].m[13];
                if (y < restY) liftY = std::max(liftY, restY - y);
            }
        };
        checkGround(data.nodeFootL, data.restFootLY);
        checkGround(data.nodeFootR, data.restFootRY);
        checkGround(data.nodeToeL, data.restToeLY);
        checkGround(data.nodeToeR, data.restToeRY);
        if (liftY > 1e-4f) {
            for (Mat4& m : worldM) m.m[13] += liftY;
        }
    }

    const std::size_t jCount = std::min<std::size_t>(data.jointNodes.size(), SkinnedGlbData::kMaxJoints);
    for (std::size_t j = 0; j < jCount; ++j) {
        const int32_t ni = data.jointNodes[j];
        if (ni >= 0 && ni < static_cast<int32_t>(worldM.size())) {
            outMats[j] = worldM[static_cast<std::size_t>(ni)] * data.inverseBindMatrices[j];
        }
    }
    if (outSockets) {
        auto copyNode = [&](int32_t ni, Mat4& dst) {
            if (ni >= 0 && ni < static_cast<int32_t>(worldM.size())) {
                dst = worldM[static_cast<std::size_t>(ni)];
            } else {
                dst = Mat4::identity();
            }
        };
        outSockets->valid = (data.nodeHandR >= 0 || data.nodeHandL >= 0 ||
                             data.nodeChest >= 0 || data.nodeHips >= 0);
        copyNode(data.nodeHips, outSockets->hips);
        copyNode(data.nodeSpine, outSockets->spine);
        copyNode(data.nodeChest, outSockets->chest);
        copyNode(data.nodeHandR, outSockets->handR);
        copyNode(data.nodeHandL, outSockets->handL);
        copyNode(data.nodeForearmL, outSockets->forearmL);
        outSockets->jointCount = static_cast<uint32_t>(jCount);
        outSockets->sourceModel = &data;
        for (std::size_t j = 0; j < jCount; ++j) {
            const int32_t ni = data.jointNodes[j];
            outSockets->jointWorld[j] = (ni >= 0 && ni < static_cast<int32_t>(worldM.size()))
                                        ? worldM[static_cast<std::size_t>(ni)]
                                        : Mat4::identity();
        }
    }
}

} // namespace

void SkinnedGlbData::computeRetargetedSkinMatrices(const SkeletonSocketCache& heroPose, Mat4 outMats[kMaxJoints]) const {
    for (int i = 0; i < kMaxJoints; ++i) outMats[i] = Mat4::identity();
    if (!heroPose.valid || !heroPose.sourceModel || jointNodes.empty()) return;
    const SkinnedGlbData& src = *heroPose.sourceModel;
    const std::size_t jCount = std::min<std::size_t>(jointNodes.size(), kMaxJoints);
    const std::size_t srcJCount = std::min<std::size_t>(heroPose.jointCount, src.jointNodes.size());

    // Look up cached int8_t[32] bone remap for this source hero skeleton (eliminates per-frame string compare/hash).
    const RetargetRemapEntry* cached = nullptr;
    for (const auto& entry : retargetCache_) {
        if (entry.src == &src && entry.srcJointCount == srcJCount) {
            cached = &entry;
            break;
        }
    }
    if (!cached) {
        auto& slot = retargetCache_[retargetCacheNext_ & 3u];
        retargetCacheNext_ = static_cast<uint8_t>((retargetCacheNext_ + 1u) & 3u);
        slot.src = &src;
        slot.srcJointCount = srcJCount;
        slot.map.fill(-1);
        for (std::size_t j = 0; j < jCount; ++j) {
            const int32_t ni = jointNodes[j];
            if (ni < 0 || ni >= static_cast<int32_t>(nodes.size())) continue;
            const std::string& boneName = nodes[static_cast<std::size_t>(ni)].name;
            int32_t matched = -1;
            if (j < srcJCount) {
                const int32_t sni = src.jointNodes[j];
                if (sni >= 0 && sni < static_cast<int32_t>(src.nodes.size()) &&
                    src.nodes[static_cast<std::size_t>(sni)].name == boneName) {
                    matched = static_cast<int32_t>(j);
                }
            }
            if (matched < 0) {
                if (auto it = src.jointIndexByName.find(boneName); it != src.jointIndexByName.end()) {
                    matched = it->second;
                }
            }
            if (matched >= 0 && matched < kMaxJoints) {
                slot.map[j] = static_cast<int8_t>(matched);
            }
        }
        cached = &slot;
    }

    for (std::size_t j = 0; j < jCount; ++j) {
        const int8_t matched = cached->map[j];
        if (matched >= 0 && static_cast<std::size_t>(matched) < heroPose.jointCount) {
            outMats[j] = heroPose.jointWorld[static_cast<std::size_t>(matched)] * inverseBindMatrices[j];
        }
    }
}

void SkinnedGlbData::evaluateSkinMatrices(AnimState anim, float phaseSec, Mat4 outMats[kMaxJoints],
                                          SkeletonSocketCache* outSockets,
                                          const MountPoseParams* mountPose) const {
    if (outSockets) *outSockets = SkeletonSocketCache{};
    if (nodes.empty() || jointNodes.empty()) {
        for (int i = 0; i < kMaxJoints; ++i) outMats[i] = Mat4::identity();
        return;
    }
    // Fast path for static models (doodads/trees/rocks/props with no animation clips)
    if (clips.empty() && !outSockets && (!mountPose || !mountPose->enabled)) {
        if (!staticBindReady_) {
            for (int i = 0; i < kMaxJoints; ++i) staticBindMats_[static_cast<std::size_t>(i)] = Mat4::identity();
            thread_local std::vector<Vec3> bT, bS;
            thread_local std::vector<Quat> bR;
            thread_local std::vector<Mat4> bW;
            SampleGlbLocalPose(*this, AnimState::Idle, 0.0f, bT, bR, bS);
            FinalizeGlbSkinMatrices(*this, bT, bR, bS, bW, staticBindMats_.data(), nullptr);
            staticBindReady_ = true;
        }
        std::memcpy(outMats, staticBindMats_.data(), sizeof(Mat4) * kMaxJoints);
        return;
    }
    for (int i = 0; i < kMaxJoints; ++i) outMats[i] = Mat4::identity();

    // Reused scratch: this runs per skinned model per frame, so per-call vectors would churn the heap.
    thread_local std::vector<Vec3> localT;
    thread_local std::vector<Quat> localR;
    thread_local std::vector<Vec3> localS;
    thread_local std::vector<Mat4> worldM;
    SampleGlbLocalPose(*this, anim, phaseSec, localT, localR, localS);
    const bool mounted = (mountPose && mountPose->enabled && anim != AnimState::Dead);
    if (mounted) {
        ApplyMountedPose(*this, *mountPose, true, localT, localR);
    }
    FinalizeGlbSkinMatrices(*this, localT, localR, localS, worldM, outMats, outSockets,
                            !mounted && anim != AnimState::Dead);
}

float SkinnedGlbData::clipDurationFor(AnimState anim) const {
    if (const GlbAnimClip* c = findClipFor(anim)) {
        const char* want = AnimStateToClipName(anim);
        if (c->name == want || (anim == AnimState::AttackCrit && c->name == "Attack")) return c->duration;
    }
    return 0.0f;
}

void SkinnedGlbData::evaluateSkinMatricesBlended(AnimState fromAnim, float fromPhaseSec,
                                                 AnimState toAnim, float toPhaseSec,
                                                 float blendAlpha, Mat4 outMats[kMaxJoints],
                                                 SkeletonSocketCache* outSockets,
                                                 const MountPoseParams* mountPose) const {
    const float w = std::clamp(blendAlpha, 0.0f, 1.0f);
    if (w >= 0.999f || fromAnim == toAnim) {
        evaluateSkinMatrices(toAnim, toPhaseSec, outMats, outSockets, mountPose);
        return;
    }
    if (w <= 0.001f) {
        evaluateSkinMatrices(fromAnim, fromPhaseSec, outMats, outSockets, mountPose);
        return;
    }
    for (int i = 0; i < kMaxJoints; ++i) outMats[i] = Mat4::identity();
    if (outSockets) *outSockets = SkeletonSocketCache{};
    if (nodes.empty() || jointNodes.empty()) return;

    thread_local std::vector<Vec3> fromT, toT;
    thread_local std::vector<Quat> fromR, toR;
    thread_local std::vector<Vec3> fromS, toS;
    thread_local std::vector<Mat4> worldM;
    SampleGlbLocalPose(*this, fromAnim, fromPhaseSec, fromT, fromR, fromS);
    SampleGlbLocalPose(*this, toAnim, toPhaseSec, toT, toR, toS);

    const std::size_t n = nodes.size();
    for (std::size_t i = 0; i < n; ++i) {
        toT[i] = fromT[i] * (1.0f - w) + toT[i] * w;
        toR[i] = SlerpQuat(fromR[i], toR[i], w);
        toS[i] = fromS[i] * (1.0f - w) + toS[i] * w;
    }
    const bool mounted = (mountPose && mountPose->enabled && fromAnim != AnimState::Dead && toAnim != AnimState::Dead);
    if (mounted) {
        ApplyMountedPose(*this, *mountPose, true, toT, toR);
    }
    FinalizeGlbSkinMatrices(*this, toT, toR, toS, worldM, outMats, outSockets,
                            !mounted && fromAnim != AnimState::Dead && toAnim != AnimState::Dead);
}

namespace {

// Builds a per-node upper-body blend mask: Spine subtree gets weight 1, Hips rotation gets 0.5,
// Root / pelvis translation / legs stay on the lower-body clip.
void BuildUpperBodyMask(const SkinnedGlbData& data, std::vector<uint8_t>& outMask) {
    const std::size_t n = data.nodes.size();
    outMask.assign(n, 0);
    int32_t spineNode = -1;
    for (std::size_t i = 0; i < n; ++i) {
        if (data.nodes[i].name == "Spine") { spineNode = static_cast<int32_t>(i); break; }
    }
    if (spineNode < 0) {
        for (std::size_t i = 0; i < n; ++i) {
            if (data.nodes[i].name == "Chest") { spineNode = static_cast<int32_t>(i); break; }
        }
    }
    if (spineNode >= 0) {
        std::vector<int32_t> stack{spineNode};
        outMask[static_cast<std::size_t>(spineNode)] = 1;
        while (!stack.empty()) {
            const int32_t cur = stack.back();
            stack.pop_back();
            for (int32_t c : data.nodes[static_cast<std::size_t>(cur)].children) {
                if (c >= 0 && c < static_cast<int32_t>(n) && !outMask[static_cast<std::size_t>(c)]) {
                    outMask[static_cast<std::size_t>(c)] = 1;
                    stack.push_back(c);
                }
            }
        }
    } else {
        // Non-standard rig fallback by semantic keywords.
        for (std::size_t i = 0; i < n; ++i) {
            const std::string& nm = data.nodes[i].name;
            if (nm.find("Spine") != std::string::npos || nm.find("Chest") != std::string::npos ||
                nm.find("Head") != std::string::npos || nm.find("Arm") != std::string::npos ||
                nm.find("Hand") != std::string::npos || nm.find("Shoulder") != std::string::npos ||
                nm.find("Clavicle") != std::string::npos || nm.find("Neck") != std::string::npos ||
                nm.find("Cape") != std::string::npos || nm.find("Weapon") != std::string::npos) {
                outMask[i] = 1;
            }
        }
    }
    // Hips (pelvis) belongs to the lower body: rotating it from the upper clip would swing the legs'
    // world matrices and cause foot-sliding, so Hips is left out of the upper-body mask entirely.
}

} // namespace

void SkinnedGlbData::evaluateSkinMatricesSplit(AnimState lowerFromAnim, float lowerFromPhaseSec,
                                               AnimState lowerAnim, float lowerPhaseSec, float lowerBlendAlpha,
                                               const UpperLayerParams& upper,
                                               Mat4 outMats[kMaxJoints],
                                               SkeletonSocketCache* outSockets,
                                               const MountPoseParams* mountPose) const {
    const float uw = std::clamp(upper.weight, 0.0f, 1.0f);
    if (!upper.enabled || uw <= 0.001f) {
        evaluateSkinMatricesBlended(lowerFromAnim, lowerFromPhaseSec, lowerAnim, lowerPhaseSec, lowerBlendAlpha,
                                    outMats, outSockets, mountPose);
        return;
    }
    for (int i = 0; i < kMaxJoints; ++i) outMats[i] = Mat4::identity();
    if (outSockets) *outSockets = SkeletonSocketCache{};
    if (nodes.empty() || jointNodes.empty()) return;

    thread_local std::vector<Vec3> fromT, lowT, upT;
    thread_local std::vector<Quat> fromR, lowR, upR;
    thread_local std::vector<Vec3> fromS, lowS, upS;
    thread_local std::vector<Mat4> worldM;

    SampleGlbLocalPose(*this, lowerAnim, lowerPhaseSec, lowT, lowR, lowS);
    const float lw = std::clamp(lowerBlendAlpha, 0.0f, 1.0f);
    if (lw < 0.999f && lowerFromAnim != lowerAnim) {
        SampleGlbLocalPose(*this, lowerFromAnim, lowerFromPhaseSec, fromT, fromR, fromS);
        for (std::size_t i = 0; i < lowT.size(); ++i) {
            lowT[i] = fromT[i] * (1.0f - lw) + lowT[i] * lw;
            lowR[i] = SlerpQuat(fromR[i], lowR[i], lw);
            lowS[i] = fromS[i] * (1.0f - lw) + lowS[i] * lw;
        }
    }

    SampleGlbLocalPose(*this, upper.anim, upper.phaseSec, upT, upR, upS);
    const float uba = std::clamp(upper.blendAlpha, 0.0f, 1.0f);
    if (uba < 0.999f && upper.fromAnim != upper.anim) {
        thread_local std::vector<Vec3> ufT, ufS;
        thread_local std::vector<Quat> ufR;
        SampleGlbLocalPose(*this, upper.fromAnim, upper.fromPhaseSec, ufT, ufR, ufS);
        for (std::size_t i = 0; i < upT.size(); ++i) {
            upT[i] = ufT[i] * (1.0f - uba) + upT[i] * uba;
            upR[i] = SlerpQuat(ufR[i], upR[i], uba);
            upS[i] = ufS[i] * (1.0f - uba) + upS[i] * uba;
        }
    }
    if (cachedUpperBodyMask_.size() != nodes.size()) {
        BuildUpperBodyMask(*this, cachedUpperBodyMask_);
    }
    const auto& upperMask = cachedUpperBodyMask_;
    for (std::size_t i = 0; i < nodes.size() && i < upperMask.size(); ++i) {
        if (upperMask[i] == 2) {
            lowR[i] = SlerpQuat(lowR[i], upR[i], uw * 0.5f);
        } else if (upperMask[i] == 1) {
            lowT[i] = lowT[i] * (1.0f - uw) + upT[i] * uw;
            lowR[i] = SlerpQuat(lowR[i], upR[i], uw);
            lowS[i] = lowS[i] * (1.0f - uw) + upS[i] * uw;
        }
    }
    const bool mounted = (mountPose && mountPose->enabled &&
                          lowerFromAnim != AnimState::Dead && lowerAnim != AnimState::Dead);
    if (mounted) {
        ApplyMountedPose(*this, *mountPose, false, lowT, lowR);
    }
    FinalizeGlbSkinMatrices(*this, lowT, lowR, lowS, worldM, outMats, outSockets,
                            !mounted && lowerFromAnim != AnimState::Dead && lowerAnim != AnimState::Dead);
}

bool HdArtPack::loadFromWmap(const std::filesystem::path& wmapPath, bool verifyChecksums, std::string* outError) {
    models_.clear();
    extractedWeapons_.clear();
    armorModels_.clear();
    modelCategories_.clear();
    terrainTextures_.clear();
    terrainNormals_.clear();
    classArt_.clear();
    abilityIconById_.clear();
    itemIconById_.clear();
    loaded_ = false;

    if (!archive_.loadFromFile(wmapPath, verifyChecksums, outError)) {
        return false;
    }

    // 1. Parse all GLB models & decode all terrain PNGs in parallel across worker threads
    //    (each thread uses its own thread_local WIC factory; final map insertion stays deterministic on main thread).
    struct GlbJob {
        std::string vpath;
        std::string stem;
        std::string cat;
        const std::vector<uint8_t>* bytes = nullptr;
        SkinnedGlbData model;
        std::string err;
        bool ok = false;
    };
    struct PngJob {
        std::string key;
        bool isNormal = false;
        const std::vector<uint8_t>* bytes = nullptr;
        RgbaImage img;
        bool ok = false;
    };

    std::vector<GlbJob> glbJobs;
    std::vector<PngJob> pngJobs;
    static constexpr std::string_view kTerrainPrefix = "textures/terrain/";

    for (const auto& [vpath, entry] : archive_.entries()) {
        if (vpath.starts_with("models/") && vpath.ends_with(".glb")) {
            GlbJob job;
            job.vpath = vpath;
            job.stem = std::filesystem::path(vpath).stem().string();
            job.cat = "other";
            const std::string_view rel(vpath.data() + 7, vpath.size() - 7); // after "models/"
            if (auto slash = rel.find('/'); slash != std::string_view::npos && slash > 0) {
                job.cat = std::string(rel.substr(0, slash));
            }
            job.bytes = &entry.data;
            glbJobs.push_back(std::move(job));
        } else if (vpath.starts_with(kTerrainPrefix) && vpath.ends_with(".png")) {
            std::string key(vpath.substr(kTerrainPrefix.size()));
            key.resize(key.size() - 4);
            bool isNormal = false;
            if (key.ends_with("_normal")) {
                key.resize(key.size() - 7);
                isNormal = true;
            }
            if (!key.empty()) {
                PngJob pj;
                pj.key = std::move(key);
                pj.isNormal = isNormal;
                pj.bytes = &entry.data;
                pngJobs.push_back(std::move(pj));
            }
        }
    }
    std::sort(glbJobs.begin(), glbJobs.end(), [](const GlbJob& a, const GlbJob& b) { return a.vpath < b.vpath; });
    std::sort(pngJobs.begin(), pngJobs.end(), [](const PngJob& a, const PngJob& b) {
        return (a.key != b.key) ? (a.key < b.key) : (a.isNormal < b.isNormal);
    });

    const std::size_t totalJobs = glbJobs.size() + pngJobs.size();
    const unsigned hwThreads = std::max(1u, std::thread::hardware_concurrency());
    const std::size_t workerCount = std::min<std::size_t>({totalJobs, static_cast<std::size_t>(hwThreads), 8u});
    if (workerCount <= 1) {
        for (auto& job : glbJobs) {
            job.ok = ParseGlbFromMemory(job.stem, job.vpath, *job.bytes, job.model, &job.err);
        }
        for (auto& pj : pngJobs) {
            pj.ok = DecodeImageFromMemory(*pj.bytes, pj.img);
        }
    } else {
        std::atomic<std::size_t> cursor{0};
        auto workerFn = [&]() {
            for (;;) {
                const std::size_t idx = cursor.fetch_add(1, std::memory_order_relaxed);
                if (idx >= totalJobs) break;
                if (idx < glbJobs.size()) {
                    auto& job = glbJobs[idx];
                    job.ok = ParseGlbFromMemory(job.stem, job.vpath, *job.bytes, job.model, &job.err);
                } else {
                    auto& pj = pngJobs[idx - glbJobs.size()];
                    pj.ok = DecodeImageFromMemory(*pj.bytes, pj.img);
                }
            }
        };
        std::vector<std::thread> pool;
        pool.reserve(workerCount - 1);
        for (std::size_t t = 1; t < workerCount; ++t) pool.emplace_back(workerFn);
        workerFn();
        for (auto& th : pool) th.join();
    }

    for (auto& job : glbJobs) {
        if (job.ok) {
            if (job.cat == "armor") {
                armorModels_[job.stem] = std::move(job.model);
            } else {
                models_[job.stem] = std::move(job.model);
                modelCategories_[job.stem] = std::move(job.cat);
            }
        } else {
            Logger::Instance().warn("HdArtPack", "解析模型 {} 失败: {}", job.vpath, job.err);
        }
    }

    // 1b. Strip baked class weapons into bodyIndices & extract canonical PBR weapon/shield sub-meshes
    extractClassWeaponsAndStripBodies();

    // 2. Commit decoded terrain PNGs into lookup maps.
    for (auto& pj : pngJobs) {
        if (!pj.ok) continue;
        if (pj.isNormal) terrainNormals_[pj.key] = std::move(pj.img);
        else terrainTextures_[pj.key] = std::move(pj.img);
    }

    // 3. Parse UI class_art_registry.json for crisp HD portraits, emblems & skill/item icons
    parseClassArtRegistry();

    loaded_ = !models_.empty();
    Logger::Instance().info("HdArtPack", "已加载 {} (模型: {}, 地形贴图: {}, 职业图标表: {})",
                            wmapPath.filename().string(), models_.size(), terrainTextures_.size(), classArt_.size());
    return loaded_;
}

void HdArtPack::parseClassArtRegistry() {
    auto txt = archive_.getTextFile("ui/class_art_registry.json");
    if (!txt) return;
    try {
        json j = json::parse(*txt);
        if (j.contains("classes") && j["classes"].is_object()) {
            for (auto& [cid, cj] : j["classes"].items()) {
                ClassArtEntry e;
                e.classId = cid;
                e.nameZh = cj.value("name_zh", cid);
                e.heroNameZh = cj.value("hero_name_zh", cid);
                e.modelKind = cj.value("model_kind", cid);
                e.portraitPath = cj.value("portrait", "ui/portraits/" + cid + ".png");
                e.emblemPath = cj.value("emblem", "");
                e.armorMasteryIcon = cj.value("armor_mastery_icon", "");
                if (cj.contains("skills_qwer") && cj["skills_qwer"].is_object()) {
                    static constexpr const char* kKeys[4] = {"Q", "W", "E", "R"};
                    for (int k = 0; k < 4; ++k) {
                        if (cj["skills_qwer"].contains(kKeys[k])) {
                            const auto& sj = cj["skills_qwer"][kKeys[k]];
                            e.qwerAbilityIds[k] = sj.value("ability_id", "");
                            e.qwerSkillIcons[k] = sj.value("icon", "");
                            if (!e.qwerAbilityIds[k].empty() && !e.qwerSkillIcons[k].empty()) {
                                abilityIconById_.try_emplace(e.qwerAbilityIds[k], e.qwerSkillIcons[k]);
                            }
                        }
                    }
                }
                if (cj.contains("equipment_combo")) {
                    const auto& eq = cj["equipment_combo"];
                    auto mapPairs = [&](const char* idsKey, const char* iconsKey) {
                        if (eq.contains(idsKey) && eq.contains(iconsKey)) {
                            const auto& ids = eq[idsKey];
                            const auto& ics = eq[iconsKey];
                            std::size_t n = std::min(ids.size(), ics.size());
                            for (std::size_t i = 0; i < n; ++i) {
                                itemIconById_[ids[i].get<std::string>()] = ics[i].get<std::string>();
                            }
                        }
                    };
                    mapPairs("armor_item_ids", "armor_item_icons");
                    mapPairs("weapon_item_ids", "weapon_item_icons");
                }
                classArt_[cid] = std::move(e);
            }
        }
        // Full skills/items tables in class_art_registry.json cover non-QWER abilities, sets & consumables
        if (j.contains("skills") && j["skills"].is_object()) {
            for (auto& [abId, sj] : j["skills"].items()) {
                std::string icon = sj.value("icon", "");
                if (!icon.empty() && archive_.getFile(icon)) abilityIconById_[abId] = icon;
            }
        }
        if (j.contains("items") && j["items"].is_object()) {
            for (auto& [itId, ij] : j["items"].items()) {
                std::string icon = ij.value("icon", "");
                if (!icon.empty() && archive_.getFile(icon)) itemIconById_[itId] = icon;
            }
        }
    } catch (...) {}

    // Merge icon maps from manifest.json art_catalog.ui (wow_skills / wow_items / hunter / class icons)
    auto mTxt = archive_.getTextFile("manifest.json");
    if (mTxt) {
        try {
            json mj = json::parse(*mTxt);
            if (mj.contains("art_catalog") && mj["art_catalog"].contains("ui")) {
                const auto& ui = mj["art_catalog"]["ui"];
                for (const char* k : {"icons_class_skills", "icons_wow_skills", "icons_hunter_skills"}) {
                    if (ui.contains(k) && ui[k].is_object()) {
                        for (auto& [abId, iv] : ui[k].items()) {
                            if (!iv.is_string()) continue;
                            std::string icon = iv.get<std::string>();
                            if (!icon.empty() && archive_.getFile(icon)) abilityIconById_[abId] = icon;
                        }
                    }
                }
                for (const char* k : {"icons_items", "icons_wow_items", "icons_hunter_items"}) {
                    if (ui.contains(k) && ui[k].is_object()) {
                        for (auto& [itId, iv] : ui[k].items()) {
                            if (!iv.is_string()) continue;
                            std::string icon = iv.get<std::string>();
                            if (!icon.empty() && archive_.getFile(icon)) itemIconById_[itId] = icon;
                        }
                    }
                }
            }
        } catch (...) {}
    }

    // Merge Hunter-specific icon registry without changing classArt_ (8-class table invariant).
    auto hTxt = archive_.getTextFile("ui/hunter_art_registry.json");
    if (!hTxt) return;
    try {
        json hj = json::parse(*hTxt);
        if (hj.contains("skills") && hj["skills"].is_object()) {
            for (auto& [abId, sj] : hj["skills"].items()) {
                std::string icon = sj.value("icon", "");
                if (!icon.empty()) abilityIconById_[abId] = icon;
            }
        }
        if (hj.contains("items") && hj["items"].is_object()) {
            for (auto& [itId, ij] : hj["items"].items()) {
                std::string icon = ij.value("icon", "");
                if (!icon.empty()) itemIconById_[itId] = icon;
            }
        }
    } catch (...) {}
}

std::optional<std::span<const uint8_t>> HdArtPack::getRawFile(std::string_view virtualPath) const {
    return archive_.getFile(virtualPath);
}

const SkinnedGlbData* HdArtPack::findModel(std::string_view kind) const {
    if (auto it = models_.find(std::string(kind)); it != models_.end()) return &it->second;
    return nullptr;
}

const SkinnedGlbData* HdArtPack::findExtractedWeapon(std::string_view key) const {
    if (auto it = extractedWeapons_.find(std::string(key)); it != extractedWeapons_.end()) return &it->second;
    return nullptr;
}

const SkinnedGlbData* HdArtPack::findArmorModel(std::string_view key) const {
    if (auto it = armorModels_.find(std::string(key)); it != armorModels_.end()) return &it->second;
    return nullptr;
}

void HdArtPack::extractClassWeaponsAndStripBodies() {
    struct ExtractSpec {
        const char* classKey;
        std::size_t rangeIndex;
        const char* outKey;
        float gripOffsetY; // shift along +Y after IBM so grip lands at (0,0,0); 0 for shields
    };
    static constexpr ExtractSpec kExtractSpecs[] = {
        {"warrior", 0, "wep_warrior_axe",    0.060f},
        {"paladin", 0, "wep_paladin_sword",  0.060f},
        {"paladin", 1, "wep_paladin_shield", 0.000f},
        {"rogue",   0, "wep_rogue_glaive_r", 0.055f},
        {"rogue",   1, "wep_rogue_glaive_l", 0.055f},
        {"mage",    0, "wep_mage_staff",     0.060f},
        {"priest",  0, "wep_priest_staff",   0.060f},
        {"warlock", 0, "wep_warlock_staff",  0.060f},
        {"druid",   0, "wep_druid_staff",    0.060f},
        {"shaman",  0, "wep_shaman_mace",    0.060f},
        {"shaman",  1, "wep_shaman_shield",  0.000f},
        {"hunter",  0, "wep_hunter_bow",     0.055f},
    };

    std::unordered_map<std::string, std::vector<std::pair<uint32_t, uint32_t>>> rangesByModel;
    if (auto metaTxt = archive_.getTextFile("models/classes/class_model_meta.json")) {
        try {
            json mj = json::parse(*metaTxt);
            if (mj.is_object()) {
                for (auto& [cls, cj] : mj.items()) {
                    if (!cj.is_object() || !cj.contains("weapon_vertex_ranges") || !cj["weapon_vertex_ranges"].is_array()) continue;
                    std::vector<std::pair<uint32_t, uint32_t>> rs;
                    for (const auto& r : cj["weapon_vertex_ranges"]) {
                        if (r.is_array() && r.size() == 2) {
                            uint32_t a = r[0].get<uint32_t>();
                            uint32_t b = r[1].get<uint32_t>();
                            if (a < b) rs.emplace_back(a, b);
                        }
                    }
                    if (!rs.empty()) rangesByModel[cls] = std::move(rs);
                }
            }
        } catch (...) {}
    }
    // Generic hero.glb (30662 verts) also has baked sword [28390..29098] + shield [29098..30662]
    if (auto it = models_.find("hero"); it != models_.end() && it->second.vertices.size() == 30662) {
        rangesByModel["hero"] = {{28390u, 29098u}, {29098u, 30662u}};
    }

    auto transformPoint = [](const Mat4& m, float x, float y, float z, float& ox, float& oy, float& oz) {
        ox = m.m[0] * x + m.m[4] * y + m.m[8] * z + m.m[12];
        oy = m.m[1] * x + m.m[5] * y + m.m[9] * z + m.m[13];
        oz = m.m[2] * x + m.m[6] * y + m.m[10] * z + m.m[14];
    };
    auto transformNormal = [](const Mat4& m, float x, float y, float z, float& ox, float& oy, float& oz) {
        float rx = m.m[0] * x + m.m[4] * y + m.m[8] * z;
        float ry = m.m[1] * x + m.m[5] * y + m.m[9] * z;
        float rz = m.m[2] * x + m.m[6] * y + m.m[10] * z;
        float len = std::sqrt(rx * rx + ry * ry + rz * rz);
        if (len > 1e-5f) { rx /= len; ry /= len; rz /= len; }
        ox = rx; oy = ry; oz = rz;
    };

    for (const auto& [clsKey, ranges] : rangesByModel) {
        auto itM = models_.find(clsKey);
        if (itM == models_.end()) continue;
        SkinnedGlbData& mdl = itM->second;
        if (mdl.vertices.empty() || mdl.indices.size() < 3) continue;

        auto inAnyWeaponRange = [&](uint32_t vi) -> bool {
            for (const auto& [a, b] : ranges) {
                if (vi >= a && vi < b) return true;
            }
            return false;
        };

        mdl.bodyIndices.clear();
        mdl.bodyIndices.reserve(mdl.indices.size());
        for (std::size_t i = 0; i + 2 < mdl.indices.size(); i += 3) {
            const uint32_t i0 = mdl.indices[i];
            const uint32_t i1 = mdl.indices[i + 1];
            const uint32_t i2 = mdl.indices[i + 2];
            if (!inAnyWeaponRange(i0) && !inAnyWeaponRange(i1) && !inAnyWeaponRange(i2)) {
                mdl.bodyIndices.push_back(i0);
                mdl.bodyIndices.push_back(i1);
                mdl.bodyIndices.push_back(i2);
            }
        }
    }

    for (const auto& spec : kExtractSpecs) {
        auto itR = rangesByModel.find(spec.classKey);
        auto itM = models_.find(spec.classKey);
        if (itR == rangesByModel.end() || itM == models_.end()) continue;
        if (spec.rangeIndex >= itR->second.size()) continue;
        const SkinnedGlbData& src = itM->second;
        const auto [r0, r1] = itR->second[spec.rangeIndex];
        if (r0 >= r1 || r1 > src.vertices.size()) continue;

        // Find dominant joint index in [r0, r1) so IBM transforms vertices into exact Hand_R / Hand_L local space
        std::array<uint32_t, SkinnedGlbData::kMaxJoints> jointCounts{};
        for (uint32_t vi = r0; vi < r1; ++vi) {
            const int j = std::clamp(static_cast<int>(std::lround(src.vertices[vi].j0)), 0, SkinnedGlbData::kMaxJoints - 1);
            jointCounts[static_cast<std::size_t>(j)]++;
        }
        std::size_t bestJoint = 0;
        uint32_t bestCount = 0;
        for (std::size_t j = 0; j < jointCounts.size(); ++j) {
            if (jointCounts[j] > bestCount) { bestCount = jointCounts[j]; bestJoint = j; }
        }
        Mat4 toLocal = Mat4::identity();
        if (bestJoint < src.inverseBindMatrices.size()) {
            toLocal = Mat4::translate({0.0f, spec.gripOffsetY, 0.0f}) * src.inverseBindMatrices[bestJoint];
        }

        SkinnedGlbData wep;
        wep.id = spec.outKey;
        wep.virtualPath = src.virtualPath + "#" + spec.outKey;
        wep.sharedTextureModelId = spec.classKey;
        wep.vertices.resize(r1 - r0);
        for (uint32_t vi = r0; vi < r1; ++vi) {
            SkinnedVertex v = src.vertices[vi];
            transformPoint(toLocal, v.px, v.py, v.pz, v.px, v.py, v.pz);
            transformNormal(toLocal, v.nx, v.ny, v.nz, v.nx, v.ny, v.nz);
            v.j0 = 0.0f; v.j1 = 0.0f; v.j2 = 0.0f; v.j3 = 0.0f;
            v.w0 = 1.0f; v.w1 = 0.0f; v.w2 = 0.0f; v.w3 = 0.0f;
            wep.vertices[vi - r0] = v;
        }
        wep.indices.reserve((r1 - r0) * 3);
        for (std::size_t i = 0; i + 2 < src.indices.size(); i += 3) {
            const uint32_t i0 = src.indices[i];
            const uint32_t i1 = src.indices[i + 1];
            const uint32_t i2 = src.indices[i + 2];
            if (i0 >= r0 && i0 < r1 && i1 >= r0 && i1 < r1 && i2 >= r0 && i2 < r1) {
                wep.indices.push_back(i0 - r0);
                wep.indices.push_back(i1 - r0);
                wep.indices.push_back(i2 - r0);
            }
        }
        if (wep.indices.empty()) continue;

        GlbNode root;
        root.name = "Root";
        wep.nodes.push_back(root);
        wep.rootNodes.push_back(0);
        wep.jointNodes.push_back(0);
        wep.inverseBindMatrices.push_back(Mat4::identity());
        extractedWeapons_[spec.outKey] = std::move(wep);
    }
}

const RgbaImage* HdArtPack::findTerrainTexture(std::string_view name) const {
    if (auto it = terrainTextures_.find(std::string(name)); it != terrainTextures_.end()) return &it->second;
    return nullptr;
}

const RgbaImage* HdArtPack::findTerrainNormalTexture(std::string_view name) const {
    if (auto it = terrainNormals_.find(std::string(name)); it != terrainNormals_.end()) return &it->second;
    return nullptr;
}

bool HdArtPack::addTerrainTextureBytes(std::string_view key, std::span<const uint8_t> bytes, bool normal) {
    if (key.empty() || bytes.empty()) return false;
    RgbaImage img;
    if (!DecodeImageFromMemory(bytes, img)) return false;
    if (normal) terrainNormals_[std::string(key)] = std::move(img);
    else terrainTextures_[std::string(key)] = std::move(img);
    return true;
}

bool HdArtPack::loadTerrainTexturesFromArchive(const WmapArchive& mapArchive) {
    static constexpr std::string_view kTerrainPrefix = "textures/terrain/";
    for (const auto& [vpath, entry] : mapArchive.entries()) {
        if (!vpath.starts_with(kTerrainPrefix) || !vpath.ends_with(".png")) continue;
        std::string key(vpath.substr(kTerrainPrefix.size()));
        key.resize(key.size() - 4);
        bool normal = false;
        if (key.ends_with("_normal")) {
            key.resize(key.size() - 7);
            normal = true;
        }
        if (key.empty()) continue;
        addTerrainTextureBytes(key, entry.data, normal);
    }
    return true;
}

bool HdArtPack::loadTerrainTexturesFromWmap(const std::filesystem::path& wmapPath, std::string* outError) {
    WmapArchive mapArchive;
    if (!mapArchive.loadFromFile(wmapPath, false, outError)) return false;
    return loadTerrainTexturesFromArchive(mapArchive);
}

void HdArtPack::releaseUploadedCpuData() {
    auto freeModelCpu = [](SkinnedGlbData& m) {
        std::vector<SkinnedVertex>().swap(m.vertices);
        std::vector<uint32_t>().swap(m.indices);
        std::vector<uint32_t>().swap(m.bodyIndices);
        std::vector<uint8_t>().swap(m.baseColorImage.pixels);
        std::vector<uint8_t>().swap(m.metalRoughImage.pixels);
    };
    for (auto& [_, m] : models_) freeModelCpu(m);
    for (auto& [_, m] : extractedWeapons_) freeModelCpu(m);
    for (auto& [_, m] : armorModels_) freeModelCpu(m);
    for (auto it = terrainTextures_.begin(); it != terrainTextures_.end(); ) {
        if (it->first.find('/') == std::string::npos) it = terrainTextures_.erase(it);
        else ++it;
    }
    for (auto it = terrainNormals_.begin(); it != terrainNormals_.end(); ) {
        if (it->first.find('/') == std::string::npos) it = terrainNormals_.erase(it);
        else ++it;
    }
    archive_.eraseByPrefix("models/");
    archive_.eraseByPrefix("textures/terrain/");
}

std::string HdArtPack::resolvePortraitPath(std::string_view modelKind) const {
    std::string p = "ui/portraits/" + std::string(modelKind) + ".png";
    if (archive_.getFile(p)) return p;
    if (archive_.getFile("ui/portraits/hero.png")) return "ui/portraits/hero.png";
    return {};
}

std::string HdArtPack::resolveAbilityIconPath(std::string_view abilityId, std::string_view heroClassId) const {
    if (!heroClassId.empty()) {
        if (auto it = classArt_.find(std::string(heroClassId)); it != classArt_.end()) {
            for (int k = 0; k < 4; ++k) {
                if (it->second.qwerAbilityIds[k] == abilityId && !it->second.qwerSkillIcons[k].empty()) {
                    return it->second.qwerSkillIcons[k];
                }
            }
        }
    }
    if (auto it = abilityIconById_.find(std::string(abilityId)); it != abilityIconById_.end()) return it->second;
    // T5 Keystone Talent-Unlocked Signature Abilities
    static const std::unordered_map<std::string_view, std::string_view> kTalentAbilityIcons = {
        // Talent-Unlocked, Boss & Creep Signature Abilities
        {"ability.boss.scarlet_consecration",  "ui/icons/class_skills/consecration.png"},
        {"ability.boss.scarlet_crusade_wrath", "ui/icons/wow_skills/avenging_wings.png"},
        {"ability.boss.scarlet_divine_storm",  "ui/icons/wow_skills/divine_storm.png"},
        {"ability.boss.scarlet_holy_mend",     "ui/icons/class_skills/holy_light.png"},
        {"ability.creep.plague_claw",          "ui/icons/class_skills/fan_of_knives.png"},
        {"ability.creep.plague_cloud",         "ui/icons/wow_skills/vampiric_touch_boss.png"},
        {"ability.class.sinister_strike",      "ui/icons/wow_skills/killing_spree.png"},
        {"ability.druid.bear_form",            "ui/icons/class_skills/bloodlust_roar.png"},
        {"ability.druid.cat_form",             "ui/icons/hunter_skills/bestial_wrath.png"},
        {"ability.druid.skull_bash",           "ui/icons/class_skills/taunt_roar.png"},
        {"ability.hunter.aspect_hawk",         "ui/icons/wow_skills/kael_phoenix_summon.png"},
        {"ability.hunter.aspect_monkey",       "ui/icons/class_skills/battle_roar.png"},
        {"ability.hunter.aspect_cheetah",      "ui/icons/class_skills/bloodlust_roar.png"},
        {"ability.hunter.aspect_viper",        "ui/icons/class_skills/shadow_bolt_leech.png"},
        {"ability.hunter.counter_shot",        "ui/icons/wow_skills/vashj_multishot.png"},
        {"ability.paladin.seal_righteousness", "ui/icons/wow_skills/kael_flame_strike.png"},
        {"ability.paladin.seal_wisdom",        "ui/icons/class_skills/moonfire.png"},
        {"ability.paladin.seal_light",         "ui/icons/wow_skills/penance.png"},
        {"ability.shaman.totem_stoneskin",     "ui/icons/wow_skills/wow_shield_wall.png"},
        {"ability.shaman.totem_windfury",      "ui/icons/class_skills/battle_roar.png"},
        {"ability.shaman.totem_searing",       "ui/icons/wow_skills/kael_flame_strike.png"},
        {"ability.shaman.totem_healing_stream", "ui/icons/class_skills/holy_light.png"},
        {"ability.warlock.drain_soul",         "ui/icons/class_skills/shadow_bolt_leech.png"},
        {"ability.warlock.soul_fire",          "ui/icons/wow_skills/fel_fireball.png"},
        {"ability.mage.counterspell",          "ui/icons/class_skills/dispel_magic.png"},
        {"ability.paladin.rebuke",             "ui/icons/wow_skills/sulfuras_slam.png"},
        {"ability.priest.silence",             "ui/icons/wow_skills/dark_slumber.png"},
        {"ability.rogue.kick",                 "ui/icons/wow_skills/shear_strike.png"},
        {"ability.shaman.wind_shear",          "ui/icons/wow_skills/typhoon.png"},
        {"ability.talent.arcane_blast",        "ui/icons/wow_skills/kael_arcane_barrage.png"},
        {"ability.talent.arcane_singularity",  "ui/icons/wow_skills/arcane_explosion.png"},
        {"ability.talent.avengers_shield",     "ui/icons/class_skills/power_word_shield.png"},
        {"ability.talent.blade_flurry",        "ui/icons/class_skills/whirlwind.png"},
        {"ability.talent.colossus_smash",      "ui/icons/wow_skills/sulfuras_slam.png"},
        {"ability.talent.crash_lightning",     "ui/icons/class_skills/thunder_clap.png"},
        {"ability.talent.divine_hymn",         "ui/icons/class_skills/holy_light.png"},
        {"ability.talent.dragons_breath",      "ui/icons/class_skills/fire_storm.png"},
        {"ability.talent.explosive_shot",      "ui/icons/class_skills/fire_storm.png"},
        {"ability.talent.feral_frenzy",        "ui/icons/wow_skills/summon_wolves.png"},
        {"ability.talent.frozen_orb",          "ui/icons/wow_skills/frost_armor_nova.png"},
        {"ability.talent.holy_shock",          "ui/icons/class_skills/holy_nova.png"},
        {"ability.talent.metamorphosis",       "ui/icons/wow_skills/metamorphosis.png"},
        {"ability.talent.power_word_barrier",  "ui/icons/class_skills/devotion_aura.png"},
        {"ability.talent.rampage",             "ui/icons/class_skills/whirlwind.png"},
        {"ability.talent.rapid_volley",        "ui/icons/wow_skills/frost_bolt_volley.png"},
        {"ability.talent.riptide",             "ui/icons/wow_skills/tranquility.png"},
        {"ability.talent.shadow_dance",        "ui/icons/wow_skills/vanish.png"},
        {"ability.talent.shadowburn",          "ui/icons/wow_skills/shadow_fissure.png"},
        {"ability.talent.shockwave",           "ui/icons/class_skills/thunder_clap.png"},
        {"ability.talent.soul_rot",            "ui/icons/wow_skills/vampiric_touch_boss.png"},
        {"ability.talent.stampede",            "ui/icons/wow_skills/summon_wolves.png"},
        {"ability.talent.starsurge",           "ui/icons/class_skills/super_nova.png"},
        {"ability.talent.stormkeeper",         "ui/icons/wow_skills/vashj_lightning_chain.png"},
        {"ability.talent.titan_fortress",      "ui/icons/talents/t_warrior_prot.png"},
        {"ability.talent.vendetta_strike",     "ui/icons/wow_skills/vashj_poison_nova.png"},
        {"ability.talent.void_torrent",        "ui/icons/class_skills/mind_blast.png"},
        {"ability.talent.wake_of_ashes",       "ui/icons/class_skills/consecration.png"},
        {"ability.talent.warlord_cleave",      "ui/icons/talents/t_warrior_arms.png"},
        {"ability.talent.wild_growth",         "ui/icons/class_skills/holy_heal_leaf.png"},
        {"ability.warlock.spell_lock",         "ui/icons/wow_skills/deceivers_ruse.png"},
        {"ability.warrior.berserker_stance",   "ui/icons/class_skills/battle_roar.png"},
        {"ability.warrior.defensive_stance",   "ui/icons/class_skills/devotion_aura.png"},
        {"ability.warrior.pummel",             "ui/icons/class_skills/war_stomp.png"},
        // Classic WoW Class Skills Expansion (35 brand-new bespoke HD icons)
        {"ability.mage.fireball",              "ui/icons/classic_skills/mage_fireball.png"},
        {"ability.mage.frost_nova",            "ui/icons/classic_skills/mage_frost_nova.png"},
        {"ability.mage.cone_of_cold",          "ui/icons/classic_skills/mage_cone_of_cold.png"},
        {"ability.mage.arcane_missiles",       "ui/icons/classic_skills/mage_arcane_missiles.png"},
        {"ability.priest.mind_flay",           "ui/icons/classic_skills/priest_mind_flay.png"},
        {"ability.priest.flash_heal",          "ui/icons/classic_skills/priest_flash_heal.png"},
        {"ability.priest.shadow_word_death",   "ui/icons/classic_skills/priest_shadow_word_death.png"},
        {"ability.warrior.bloodthirst",        "ui/icons/classic_skills/warrior_bloodthirst.png"},
        {"ability.warrior.shield_slam",        "ui/icons/classic_skills/warrior_shield_slam.png"},
        {"ability.warrior.battle_shout",       "ui/icons/classic_skills/warrior_battle_shout.png"},
        {"ability.rogue.backstab",             "ui/icons/classic_skills/rogue_backstab.png"},
        {"ability.rogue.rupture",              "ui/icons/classic_skills/rogue_rupture.png"},
        {"ability.rogue.slice_and_dice",       "ui/icons/classic_skills/rogue_slice_and_dice.png"},
        {"ability.warlock.shadow_bolt",        "ui/icons/classic_skills/warlock_shadow_bolt.png"},
        {"ability.warlock.corruption",         "ui/icons/classic_skills/warlock_corruption.png"},
        {"ability.warlock.immolate",           "ui/icons/classic_skills/warlock_immolate.png"},
        {"ability.warlock.life_tap",           "ui/icons/classic_skills/warlock_life_tap.png"},
        {"ability.warlock.fear",               "ui/icons/classic_skills/warlock_fear.png"},
        {"ability.paladin.crusader_strike",    "ui/icons/classic_skills/paladin_crusader_strike.png"},
        {"ability.paladin.divine_shield",      "ui/icons/classic_skills/paladin_divine_shield.png"},
        {"ability.paladin.flash_of_light",     "ui/icons/classic_skills/paladin_flash_of_light.png"},
        {"ability.paladin.exorcism",           "ui/icons/classic_skills/paladin_exorcism.png"},
        {"ability.druid.wrath",                "ui/icons/classic_skills/druid_wrath.png"},
        {"ability.druid.shred",                "ui/icons/classic_skills/druid_shred.png"},
        {"ability.druid.swipe",                "ui/icons/classic_skills/druid_swipe.png"},
        {"ability.druid.rejuvenation",         "ui/icons/classic_skills/druid_rejuvenation.png"},
        {"ability.druid.barkskin",             "ui/icons/classic_skills/druid_barkskin.png"},
        {"ability.shaman.lightning_bolt",      "ui/icons/classic_skills/shaman_lightning_bolt.png"},
        {"ability.shaman.stormstrike",         "ui/icons/classic_skills/shaman_stormstrike.png"},
        {"ability.shaman.flame_shock",         "ui/icons/classic_skills/shaman_flame_shock.png"},
        {"ability.shaman.chain_heal",          "ui/icons/classic_skills/shaman_chain_heal.png"},
        {"ability.hunter.arcane_shot",         "ui/icons/classic_skills/hunter_arcane_shot.png"},
        {"ability.hunter.serpent_sting",       "ui/icons/classic_skills/hunter_serpent_sting.png"},
        {"ability.hunter.kill_shot",           "ui/icons/classic_skills/hunter_kill_shot.png"},
        {"ability.hunter.steady_shot",         "ui/icons/classic_skills/hunter_steady_shot.png"},
        {"ability.class.whirlwind",            "ui/icons/classic_skills/warrior_whirlwind.png"},
        {"ability.wow.vanish",                 "ui/icons/classic_skills/rogue_vanish.png"},
        {"ability.wow.killing_spree",          "ui/icons/classic_skills/rogue_killing_spree.png"},
        {"ability.class.consecration",         "ui/icons/classic_skills/paladin_consecration.png"},
        {"ability.class.mind_blast",           "ui/icons/classic_skills/priest_mind_blast.png"},
        {"ability.class.holy_nova",            "ui/icons/classic_skills/priest_holy_nova.png"},
        {"ability.class.frost_shock",          "ui/icons/classic_skills/shaman_frost_shock.png"},
        {"ability.base.polymorph",             "ui/icons/classic_skills/mage_polymorph.png"},
        {"ability.mage.evocation",             "ui/icons/classic_skills/mage_evocation.png"},
    };
    if (auto it = kTalentAbilityIcons.find(abilityId); it != kTalentAbilityIcons.end()) {
        std::string p(it->second);
        if (archive_.getFile(p)) return p;
    }
    // Direct stem heuristic for base & WoW abilities
    std::string stem(abilityId);
    if (auto dot = stem.rfind('.'); dot != std::string::npos) stem = stem.substr(dot + 1);
    std::string c1 = "ui/icons/class_skills/" + stem + ".png";
    if (archive_.getFile(c1)) return c1;
    std::string c2 = "ui/icons/abilities/" + stem + ".png";
    if (archive_.getFile(c2)) return c2;
    std::string c3 = "ui/icons/wow_skills/" + stem + ".png";
    if (archive_.getFile(c3)) return c3;
    std::string c4 = "ui/icons/wow_skills/wow_" + stem + ".png";
    if (archive_.getFile(c4)) return c4;
    return {};
}

std::string HdArtPack::resolveItemIconPath(std::string_view itemId) const {
    if (auto it = itemIconById_.find(std::string(itemId)); it != itemIconById_.end()) return it->second;
    if (itemId == "item.wow.dragonstalker_helm")     return resolveItemIconPath("item.class.dragonstalker_helm");
    if (itemId == "item.wow.dragonstalker_shoulder") return resolveItemIconPath("item.set6.dragonstalker_shoulder");
    if (itemId == "item.wow.dragonstalker_chest")    return resolveItemIconPath("item.class.dragonstalker_chest");
    if (itemId == "item.wow.dragonstalker_hands")    return resolveItemIconPath("item.set6.dragonstalker_hands");
    if (itemId == "item.wow.dragonstalker_legs")     return resolveItemIconPath("item.class.dragonstalker_legs");
    if (itemId == "item.wow.dragonstalker_boots")    return resolveItemIconPath("item.class.dragonstalker_boots");
    std::string stem(itemId);
    if (auto dot = stem.rfind('.'); dot != std::string::npos) stem = stem.substr(dot + 1);
    std::string c1 = "ui/icons/class_items/" + stem + ".png";
    if (archive_.getFile(c1)) return c1;
    std::string c2 = "ui/icons/items/" + stem + ".png";
    if (archive_.getFile(c2)) return c2;
    std::string c3 = "ui/icons/wow_items/" + stem + ".png";
    if (archive_.getFile(c3)) return c3;
    std::string c4 = "ui/icons/hunter_items/" + stem + ".png";
    if (archive_.getFile(c4)) return c4;
    return {};
}

std::string HdArtPack::resolveClassEmblemPath(std::string_view heroClassId) const {
    if (heroClassId.empty()) return {};
    if (auto it = classArt_.find(std::string(heroClassId)); it != classArt_.end() && !it->second.emblemPath.empty()) {
        if (archive_.getFile(it->second.emblemPath)) return it->second.emblemPath;
    }
    std::string direct = "ui/icons/classes/" + std::string(heroClassId) + "_emblem.png";
    if (archive_.getFile(direct)) return direct;
    return {};
}

std::string HdArtPack::resolveArmorMasteryPath(ArmorClass armorClass) const {
    const char* stem = nullptr;
    switch (armorClass) {
        case ArmorClass::Cloth:   stem = "cloth"; break;
        case ArmorClass::Leather: stem = "leather"; break;
        case ArmorClass::Mail:    stem = "mail"; break;
        case ArmorClass::Plate:   stem = "plate"; break;
        default: return {};
    }
    std::string p = std::string("ui/icons/armor_mastery/") + stem + ".png";
    if (archive_.getFile(p)) return p;
    return {};
}

std::string HdArtPack::resolveSetIconPath(std::string_view setId) const {
    if (setId.empty()) return {};
    std::string stem(setId);
    if (auto dot = stem.rfind('.'); dot != std::string::npos) stem = stem.substr(dot + 1);
    std::string p = "ui/icons/sets/" + stem + ".png";
    if (archive_.getFile(p)) return p;
    return {};
}

std::string HdArtPack::resolveTalentIconPath(std::string_view talentId) const {
    if (talentId.empty()) return {};
    static const std::unordered_map<std::string_view, std::string_view> kTalentIcons = {
        // mage · 冰霜
        {"talent.mage.frost_c3_t1",                                    "ui/icons/class_skills/mind_blast.png"},
        {"talent.mage.frost_c3_t2",                                    "ui/icons/class_skills/battle_roar.png"},
        {"talent.mage.frost_c3_t3",                                    "ui/icons/class_skills/holy_heal_leaf.png"},
        {"talent.mage.frost_c3_t4",                                    "ui/icons/class_skills/starfall.png"},
        {"talent.mage.frost_c3_t5",                                    "ui/icons/wow_skills/execute.png"},
        {"talent.mage.frost_c3_t6",                                    "ui/icons/class_skills/dispel_magic.png"},
        {"talent.mage.frost",                                          "ui/icons/talents/t_mage_frost.png"},
        {"talent.mage.frost_improved_blizzard",                        "ui/icons/wow_skills/blizzard.png"},
        {"talent.mage.ice_barrier",                                    "ui/icons/wow_skills/ice_block.png"},
        {"talent.mage.frostbite",                                      "ui/icons/wow_skills/frostbolt.png"},
        {"talent.mage.blizzard_mastery",                               "ui/icons/wow_skills/blizzard.png"},
        {"talent.mage.piercing_ice",                                   "ui/icons/class_skills/frost_nova.png"},
        {"talent.mage.cold_snap",                                      "ui/icons/wow_skills/ice_block.png"},
        {"talent.mage.frost_improved_frostbolt",                       "ui/icons/wow_skills/frostbolt.png"},
        {"talent.mage.frost_expertise",                                "ui/icons/wow_skills/blizzard.png"},
        {"talent.mage.frost_vigor",                                    "ui/icons/talents/t_mage_frost.png"},
        {"talent.mage.frost_grand_master",                             "ui/icons/wow_skills/blizzard.png"},
        {"talent.mage.frost_will",                                     "ui/icons/talents/t_mage_frost.png"},
        {"talent.mage.frozen_orb_key",                                 "ui/icons/wow_skills/frost_armor_nova.png"},
        // mage · 火焰
        {"talent.mage.fire_c3_t1",                                     "ui/icons/class_skills/mind_blast.png"},
        {"talent.mage.fire_c3_t2",                                     "ui/icons/class_skills/battle_roar.png"},
        {"talent.mage.fire_c3_t3",                                     "ui/icons/class_skills/holy_heal_leaf.png"},
        {"talent.mage.fire_c3_t4",                                     "ui/icons/class_skills/starfall.png"},
        {"talent.mage.fire_c3_t5",                                     "ui/icons/wow_skills/execute.png"},
        {"talent.mage.fire_c3_t6",                                     "ui/icons/class_skills/dispel_magic.png"},
        {"talent.mage.fire",                                           "ui/icons/talents/t_mage_fire.png"},
        {"talent.mage.fire_improved_pyroblast",                        "ui/icons/wow_skills/pyroblast.png"},
        {"talent.mage.living_flame",                                   "ui/icons/wow_skills/living_bomb.png"},
        {"talent.mage.combustion",                                     "ui/icons/class_skills/fire_storm.png"},
        {"talent.mage.pyroblast_mastery",                              "ui/icons/wow_skills/pyroblast.png"},
        {"talent.mage.blazing_blink",                                  "ui/icons/class_skills/fire_storm.png"},
        {"talent.mage.fire_power",                                     "ui/icons/wow_skills/living_bomb.png"},
        {"talent.mage.fire_improved_arcane_blink",                     "ui/icons/class_skills/blink.png"},
        {"talent.mage.fire_expertise",                                 "ui/icons/wow_skills/pyroblast.png"},
        {"talent.mage.fire_vigor",                                     "ui/icons/talents/t_mage_fire.png"},
        {"talent.mage.fire_grand_master",                              "ui/icons/wow_skills/pyroblast.png"},
        {"talent.mage.fire_will",                                      "ui/icons/talents/t_mage_fire.png"},
        {"talent.mage.dragons_breath_key",                             "ui/icons/class_skills/fire_storm.png"},
        // mage · 奥术
        {"talent.mage.arcane_c3_t1",                                   "ui/icons/class_skills/mind_blast.png"},
        {"talent.mage.arcane_c3_t2",                                   "ui/icons/class_skills/battle_roar.png"},
        {"talent.mage.arcane_c3_t3",                                   "ui/icons/class_skills/holy_heal_leaf.png"},
        {"talent.mage.arcane_c3_t4",                                   "ui/icons/class_skills/starfall.png"},
        {"talent.mage.arcane_c3_t5",                                   "ui/icons/wow_skills/execute.png"},
        {"talent.mage.arcane_c3_t6",                                   "ui/icons/class_skills/dispel_magic.png"},
        {"talent.mage.arcane_spec",                                    "ui/icons/class_skills/summon_elemental.png"},
        {"talent.mage.arcane_improved_summon_water_elemental",         "ui/icons/class_skills/summon_elemental.png"},
        {"talent.mage.arcane_focus",                                   "ui/icons/class_skills/summon_elemental.png"},
        {"talent.mage.arcane_resolve",                                 "ui/icons/class_skills/summon_elemental.png"},
        {"talent.mage.summon_water_elemental_mastery",                 "ui/icons/class_skills/summon_elemental.png"},
        {"talent.mage.arcane_improved_frostbolt",                      "ui/icons/wow_skills/frostbolt.png"},
        {"talent.mage.frostbolt_adept",                                "ui/icons/class_skills/summon_elemental.png"},
        {"talent.mage.arcane_improved_arcane_blink",                   "ui/icons/wow_skills/frostbolt.png"},
        {"talent.mage.arcane_expertise",                               "ui/icons/class_skills/summon_elemental.png"},
        {"talent.mage.arcane_vigor",                                   "ui/icons/class_skills/summon_elemental.png"},
        {"talent.mage.arcane_grand_master",                            "ui/icons/class_skills/summon_elemental.png"},
        {"talent.mage.arcane_will",                                    "ui/icons/class_skills/summon_elemental.png"},
        {"talent.mage.arcane_key",                                     "ui/icons/wow_skills/kael_arcane_barrage.png"},
        // priest · 神圣
        {"talent.priest.holy_c3_t1",                                   "ui/icons/class_skills/evocation.png"},
        {"talent.priest.holy_c3_t2",                                   "ui/icons/wow_skills/execute.png"},
        {"talent.priest.holy_c3_t3",                                   "ui/icons/class_skills/mind_blast.png"},
        {"talent.priest.holy_c3_t4",                                   "ui/icons/wow_skills/wow_shield_wall.png"},
        {"talent.priest.holy_c3_t5",                                   "ui/icons/class_skills/evocation.png"},
        {"talent.priest.holy_c3_t6",                                   "ui/icons/wow_skills/lay_on_hands.png"},
        {"talent.priest.holy",                                         "ui/icons/talents/t_priest_holy.png"},
        {"talent.priest.holy_improved_penance",                        "ui/icons/wow_skills/penance.png"},
        {"talent.priest.divine_aegis",                                 "ui/icons/class_skills/power_word_shield.png"},
        {"talent.priest.penance_grace",                                "ui/icons/wow_skills/penance.png"},
        {"talent.priest.guardian_angel",                               "ui/icons/wow_skills/guardian_spirit.png"},
        {"talent.priest.penance_radiance",                             "ui/icons/wow_skills/penance.png"},
        {"talent.priest.serendipity",                                  "ui/icons/class_skills/power_word_shield.png"},
        {"talent.priest.holy_improved_guardian_spirit",                "ui/icons/wow_skills/guardian_spirit.png"},
        {"talent.priest.holy_expertise",                               "ui/icons/wow_skills/penance.png"},
        {"talent.priest.holy_vigor",                                   "ui/icons/talents/t_priest_holy.png"},
        {"talent.priest.holy_grand_master",                            "ui/icons/wow_skills/penance.png"},
        {"talent.priest.holy_will",                                    "ui/icons/talents/t_priest_holy.png"},
        {"talent.priest.divine_hymn_key",                              "ui/icons/class_skills/holy_light.png"},
        // priest · 暗影
        {"talent.priest.shadow_c3_t1",                                 "ui/icons/class_skills/mind_blast.png"},
        {"talent.priest.shadow_c3_t2",                                 "ui/icons/class_skills/battle_roar.png"},
        {"talent.priest.shadow_c3_t3",                                 "ui/icons/class_skills/holy_heal_leaf.png"},
        {"talent.priest.shadow_c3_t4",                                 "ui/icons/class_skills/starfall.png"},
        {"talent.priest.shadow_c3_t5",                                 "ui/icons/wow_skills/execute.png"},
        {"talent.priest.shadow_c3_t6",                                 "ui/icons/class_skills/dispel_magic.png"},
        {"talent.priest.shadow",                                       "ui/icons/talents/t_priest_shadow.png"},
        {"talent.priest.shadow_improved_shadow_word_pain",             "ui/icons/wow_skills/shadow_word_pain.png"},
        {"talent.priest.shadow_weaving",                               "ui/icons/wow_skills/shadow_word_pain.png"},
        {"talent.priest.psychic_terror",                               "ui/icons/wow_skills/psychic_scream.png"},
        {"talent.priest.void_eruption",                                "ui/icons/class_skills/mind_blast.png"},
        {"talent.priest.psychic_horror",                               "ui/icons/wow_skills/psychic_scream.png"},
        {"talent.priest.shadowform_mastery",                           "ui/icons/wow_skills/shadow_word_pain.png"},
        {"talent.priest.shadow_improved_psychic_scream",               "ui/icons/wow_skills/psychic_scream.png"},
        {"talent.priest.shadow_expertise",                             "ui/icons/wow_skills/shadow_word_pain.png"},
        {"talent.priest.shadow_vigor",                                 "ui/icons/talents/t_priest_shadow.png"},
        {"talent.priest.shadow_grand_master",                          "ui/icons/wow_skills/shadow_word_pain.png"},
        {"talent.priest.shadow_will",                                  "ui/icons/talents/t_priest_shadow.png"},
        {"talent.priest.void_torrent_key",                             "ui/icons/class_skills/mind_blast.png"},
        // priest · 戒律
        {"talent.priest.discipline_c3_t1",                             "ui/icons/class_skills/evocation.png"},
        {"talent.priest.discipline_c3_t2",                             "ui/icons/wow_skills/execute.png"},
        {"talent.priest.discipline_c3_t3",                             "ui/icons/class_skills/mind_blast.png"},
        {"talent.priest.discipline_c3_t4",                             "ui/icons/wow_skills/wow_shield_wall.png"},
        {"talent.priest.discipline_c3_t5",                             "ui/icons/class_skills/evocation.png"},
        {"talent.priest.discipline_c3_t6",                             "ui/icons/wow_skills/lay_on_hands.png"},
        {"talent.priest.discipline_spec",                              "ui/icons/class_skills/power_word_shield.png"},
        {"talent.priest.discipline_improved_power_word_shield",        "ui/icons/class_skills/power_word_shield.png"},
        {"talent.priest.discipline_focus",                             "ui/icons/class_skills/power_word_shield.png"},
        {"talent.priest.discipline_resolve",                           "ui/icons/class_skills/power_word_shield.png"},
        {"talent.priest.power_word_shield_mastery",                    "ui/icons/class_skills/power_word_shield.png"},
        {"talent.priest.discipline_improved_mass_dispel",              "ui/icons/class_skills/dispel_magic.png"},
        {"talent.priest.mass_dispel_adept",                            "ui/icons/class_skills/power_word_shield.png"},
        {"talent.priest.discipline_improved_guardian_spirit",          "ui/icons/class_skills/dispel_magic.png"},
        {"talent.priest.discipline_expertise",                         "ui/icons/class_skills/power_word_shield.png"},
        {"talent.priest.discipline_vigor",                             "ui/icons/class_skills/power_word_shield.png"},
        {"talent.priest.discipline_grand_master",                      "ui/icons/class_skills/power_word_shield.png"},
        {"talent.priest.discipline_will",                              "ui/icons/class_skills/power_word_shield.png"},
        {"talent.priest.discipline_key",                               "ui/icons/class_skills/devotion_aura.png"},
        // warrior · 武器
        {"talent.warrior.arms_c3_t1",                                  "ui/icons/hunter_skills/aimed_shot.png"},
        {"talent.warrior.arms_c3_t2",                                  "ui/icons/class_skills/battle_roar.png"},
        {"talent.warrior.arms_c3_t3",                                  "ui/icons/class_skills/shadowstep.png"},
        {"talent.warrior.arms_c3_t4",                                  "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.warrior.arms_c3_t5",                                  "ui/icons/wow_skills/execute.png"},
        {"talent.warrior.arms_c3_t6",                                  "ui/icons/hunter_skills/multi_shot.png"},
        {"talent.warrior.arms",                                        "ui/icons/talents/t_warrior_arms.png"},
        {"talent.warrior.arms_improved_bladestorm",                    "ui/icons/wow_skills/bladestorm.png"},
        {"talent.warrior.mortal_mastery",                              "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.warrior.sudden_death",                                "ui/icons/wow_skills/execute.png"},
        {"talent.warrior.bladestorm_king",                             "ui/icons/wow_skills/bladestorm.png"},
        {"talent.warrior.mortal_execution",                            "ui/icons/wow_skills/execute.png"},
        {"talent.warrior.tactician",                                   "ui/icons/class_skills/battle_roar.png"},
        {"talent.warrior.arms_improved_mortal_strike",                 "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.warrior.arms_expertise",                              "ui/icons/wow_skills/bladestorm.png"},
        {"talent.warrior.arms_vigor",                                  "ui/icons/talents/t_warrior_arms.png"},
        {"talent.warrior.arms_grand_master",                           "ui/icons/wow_skills/bladestorm.png"},
        {"talent.warrior.arms_will",                                   "ui/icons/talents/t_warrior_arms.png"},
        {"talent.warrior.colossus_smash_key",                          "ui/icons/wow_skills/sulfuras_slam.png"},
        // warrior · 防护
        {"talent.warrior.protection_c3_t1",                            "ui/icons/hunter_skills/aimed_shot.png"},
        {"talent.warrior.protection_c3_t2",                            "ui/icons/wow_skills/lay_on_hands.png"},
        {"talent.warrior.protection_c3_t3",                            "ui/icons/wow_skills/wow_bloodlust.png"},
        {"talent.warrior.protection_c3_t4",                            "ui/icons/wow_skills/avenging_wings.png"},
        {"talent.warrior.protection_c3_t5",                            "ui/icons/wow_skills/wow_shield_wall.png"},
        {"talent.warrior.protection_c3_t6",                            "ui/icons/wow_skills/execute.png"},
        {"talent.warrior.prot",                                        "ui/icons/talents/t_warrior_prot.png"},
        {"talent.warrior.protection_improved_thunder_clap",            "ui/icons/wow_skills/wow_thunder_clap.png"},
        {"talent.warrior.bulwark_guard",                               "ui/icons/wow_skills/wow_shield_wall.png"},
        {"talent.warrior.thunder_shock",                               "ui/icons/class_skills/thunder_clap.png"},
        {"talent.warrior.unbreakable_will",                            "ui/icons/class_skills/taunt_roar.png"},
        {"talent.warrior.improved_clap",                               "ui/icons/class_skills/thunder_clap.png"},
        {"talent.warrior.bastion_of_defense",                          "ui/icons/wow_skills/wow_shield_wall.png"},
        {"talent.warrior.protection_improved_shield_wall",             "ui/icons/wow_skills/wow_shield_wall.png"},
        {"talent.warrior.protection_expertise",                        "ui/icons/wow_skills/wow_thunder_clap.png"},
        {"talent.warrior.protection_vigor",                            "ui/icons/talents/t_warrior_prot.png"},
        {"talent.warrior.protection_grand_master",                     "ui/icons/wow_skills/wow_thunder_clap.png"},
        {"talent.warrior.protection_will",                             "ui/icons/talents/t_warrior_prot.png"},
        {"talent.warrior.shockwave_key",                               "ui/icons/class_skills/thunder_clap.png"},
        // warrior · 狂怒
        {"talent.warrior.fury_c3_t1",                                  "ui/icons/hunter_skills/aimed_shot.png"},
        {"talent.warrior.fury_c3_t2",                                  "ui/icons/class_skills/battle_roar.png"},
        {"talent.warrior.fury_c3_t3",                                  "ui/icons/class_skills/shadowstep.png"},
        {"talent.warrior.fury_c3_t4",                                  "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.warrior.fury_c3_t5",                                  "ui/icons/wow_skills/execute.png"},
        {"talent.warrior.fury_c3_t6",                                  "ui/icons/hunter_skills/multi_shot.png"},
        {"talent.warrior.fury_spec",                                   "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.warrior.fury_improved_mortal_strike",                 "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.warrior.fury_focus",                                  "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.warrior.fury_resolve",                                "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.warrior.mortal_strike_mastery",                       "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.warrior.fury_improved_execute",                       "ui/icons/wow_skills/execute.png"},
        {"talent.warrior.execute_adept",                               "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.warrior.fury_improved_bladestorm",                    "ui/icons/wow_skills/execute.png"},
        {"talent.warrior.fury_expertise",                              "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.warrior.fury_vigor",                                  "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.warrior.fury_grand_master",                           "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.warrior.fury_will",                                   "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.warrior.fury_key",                                    "ui/icons/class_skills/whirlwind.png"},
        // rogue · 刺杀
        {"talent.rogue.assassination_c3_t1",                           "ui/icons/hunter_skills/aimed_shot.png"},
        {"talent.rogue.assassination_c3_t2",                           "ui/icons/class_skills/battle_roar.png"},
        {"talent.rogue.assassination_c3_t3",                           "ui/icons/wow_skills/vanish.png"},
        {"talent.rogue.assassination_c3_t4",                           "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.rogue.assassination_c3_t5",                           "ui/icons/wow_skills/execute.png"},
        {"talent.rogue.assassination_c3_t6",                           "ui/icons/hunter_skills/multi_shot.png"},
        {"talent.rogue.poison",                                        "ui/icons/talents/t_rogue_poison.png"},
        {"talent.rogue.assassination_improved_venom_fan_of_knives",    "ui/icons/class_skills/fan_of_knives.png"},
        {"talent.rogue.crimson_fan",                                   "ui/icons/class_skills/fan_of_knives.png"},
        {"talent.rogue.lethal_toxin",                                  "ui/icons/wow_skills/kidney_shot.png"},
        {"talent.rogue.venom_eviscerate",                              "ui/icons/class_skills/eviscerate.png"},
        {"talent.rogue.kidney_precision",                              "ui/icons/wow_skills/kidney_shot.png"},
        {"talent.rogue.venomous_wounds",                               "ui/icons/class_skills/fan_of_knives.png"},
        {"talent.rogue.assassination_improved_eviscerate",             "ui/icons/class_skills/eviscerate.png"},
        {"talent.rogue.assassination_expertise",                       "ui/icons/class_skills/fan_of_knives.png"},
        {"talent.rogue.assassination_vigor",                           "ui/icons/talents/t_rogue_poison.png"},
        {"talent.rogue.assassination_grand_master",                    "ui/icons/class_skills/fan_of_knives.png"},
        {"talent.rogue.assassination_will",                            "ui/icons/talents/t_rogue_poison.png"},
        {"talent.rogue.vendetta_key",                                  "ui/icons/wow_skills/vashj_poison_nova.png"},
        // rogue · 敏锐
        {"talent.rogue.subtlety_c3_t1",                                "ui/icons/hunter_skills/aimed_shot.png"},
        {"talent.rogue.subtlety_c3_t2",                                "ui/icons/class_skills/battle_roar.png"},
        {"talent.rogue.subtlety_c3_t3",                                "ui/icons/wow_skills/vanish.png"},
        {"talent.rogue.subtlety_c3_t4",                                "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.rogue.subtlety_c3_t5",                                "ui/icons/wow_skills/execute.png"},
        {"talent.rogue.subtlety_c3_t6",                                "ui/icons/hunter_skills/multi_shot.png"},
        {"talent.rogue.shadow",                                        "ui/icons/talents/t_rogue_shadow.png"},
        {"talent.rogue.subtlety_improved_sinister_strike",             "ui/icons/class_skills/eviscerate.png"},
        {"talent.rogue.night_stalker",                                 "ui/icons/wow_skills/vanish.png"},
        {"talent.rogue.shadow_cloak",                                  "ui/icons/wow_skills/cloak_of_shadows.png"},
        {"talent.rogue.killing_dance",                                 "ui/icons/wow_skills/killing_spree.png"},
        {"talent.rogue.shadowstep_ambush",                             "ui/icons/class_skills/shadowstep.png"},
        {"talent.rogue.master_of_subtlety",                            "ui/icons/wow_skills/vanish.png"},
        {"talent.rogue.subtlety_improved_shadowstep_ambush",           "ui/icons/class_skills/shadowstep.png"},
        {"talent.rogue.subtlety_expertise",                            "ui/icons/class_skills/eviscerate.png"},
        {"talent.rogue.subtlety_vigor",                                "ui/icons/talents/t_rogue_shadow.png"},
        {"talent.rogue.subtlety_grand_master",                         "ui/icons/class_skills/eviscerate.png"},
        {"talent.rogue.subtlety_will",                                 "ui/icons/talents/t_rogue_shadow.png"},
        {"talent.rogue.shadow_dance_key",                              "ui/icons/wow_skills/vanish.png"},
        // rogue · 战斗
        {"talent.rogue.combat_c3_t1",                                  "ui/icons/hunter_skills/aimed_shot.png"},
        {"talent.rogue.combat_c3_t2",                                  "ui/icons/class_skills/battle_roar.png"},
        {"talent.rogue.combat_c3_t3",                                  "ui/icons/wow_skills/vanish.png"},
        {"talent.rogue.combat_c3_t4",                                  "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.rogue.combat_c3_t5",                                  "ui/icons/wow_skills/execute.png"},
        {"talent.rogue.combat_c3_t6",                                  "ui/icons/hunter_skills/multi_shot.png"},
        {"talent.rogue.combat_spec",                                   "ui/icons/class_skills/eviscerate.png"},
        {"talent.rogue.combat_improved_sinister_strike",               "ui/icons/class_skills/eviscerate.png"},
        {"talent.rogue.combat_focus",                                  "ui/icons/class_skills/eviscerate.png"},
        {"talent.rogue.combat_resolve",                                "ui/icons/class_skills/eviscerate.png"},
        {"talent.rogue.sinister_strike_mastery",                       "ui/icons/class_skills/eviscerate.png"},
        {"talent.rogue.combat_improved_eviscerate",                    "ui/icons/class_skills/eviscerate.png"},
        {"talent.rogue.eviscerate_adept",                              "ui/icons/class_skills/eviscerate.png"},
        {"talent.rogue.combat_improved_venom_fan_of_knives",           "ui/icons/class_skills/eviscerate.png"},
        {"talent.rogue.combat_expertise",                              "ui/icons/class_skills/eviscerate.png"},
        {"talent.rogue.combat_vigor",                                  "ui/icons/class_skills/eviscerate.png"},
        {"talent.rogue.combat_grand_master",                           "ui/icons/class_skills/eviscerate.png"},
        {"talent.rogue.combat_will",                                   "ui/icons/class_skills/eviscerate.png"},
        {"talent.rogue.combat_key",                                    "ui/icons/class_skills/whirlwind.png"},
        // warlock · 痛苦
        {"talent.warlock.affliction_c3_t1",                            "ui/icons/class_skills/mind_blast.png"},
        {"talent.warlock.affliction_c3_t2",                            "ui/icons/class_skills/battle_roar.png"},
        {"talent.warlock.affliction_c3_t3",                            "ui/icons/class_skills/holy_heal_leaf.png"},
        {"talent.warlock.affliction_c3_t4",                            "ui/icons/class_skills/starfall.png"},
        {"talent.warlock.affliction_c3_t5",                            "ui/icons/wow_skills/execute.png"},
        {"talent.warlock.affliction_c3_t6",                            "ui/icons/class_skills/dispel_magic.png"},
        {"talent.warlock.affl",                                        "ui/icons/talents/t_warlock_affl.png"},
        {"talent.warlock.affliction_improved_curse_of_agony",          "ui/icons/class_skills/curse_agony.png"},
        {"talent.warlock.agony_amplified",                             "ui/icons/class_skills/curse_agony.png"},
        {"talent.warlock.soul_leech",                                  "ui/icons/wow_skills/death_coil.png"},
        {"talent.warlock.dark_harvest",                                "ui/icons/wow_skills/vampiric_touch_boss.png"},
        {"talent.warlock.coil_siphon",                                 "ui/icons/wow_skills/death_coil.png"},
        {"talent.warlock.haunt_mastery",                               "ui/icons/class_skills/curse_agony.png"},
        {"talent.warlock.affliction_improved_death_coil",              "ui/icons/wow_skills/death_coil.png"},
        {"talent.warlock.affliction_expertise",                        "ui/icons/class_skills/curse_agony.png"},
        {"talent.warlock.affliction_vigor",                            "ui/icons/talents/t_warlock_affl.png"},
        {"talent.warlock.affliction_grand_master",                     "ui/icons/class_skills/curse_agony.png"},
        {"talent.warlock.affliction_will",                             "ui/icons/talents/t_warlock_affl.png"},
        {"talent.warlock.soul_rot_key",                                "ui/icons/wow_skills/vampiric_touch_boss.png"},
        // warlock · 毁灭
        {"talent.warlock.destruction_c3_t1",                           "ui/icons/class_skills/mind_blast.png"},
        {"talent.warlock.destruction_c3_t2",                           "ui/icons/class_skills/battle_roar.png"},
        {"talent.warlock.destruction_c3_t3",                           "ui/icons/class_skills/holy_heal_leaf.png"},
        {"talent.warlock.destruction_c3_t4",                           "ui/icons/class_skills/starfall.png"},
        {"talent.warlock.destruction_c3_t5",                           "ui/icons/wow_skills/execute.png"},
        {"talent.warlock.destruction_c3_t6",                           "ui/icons/class_skills/dispel_magic.png"},
        {"talent.warlock.destro",                                      "ui/icons/talents/t_warlock_destro.png"},
        {"talent.warlock.destruction_improved_chaos_bolt",             "ui/icons/wow_skills/wow_chaos_bolt.png"},
        {"talent.warlock.hellfire_fury",                               "ui/icons/wow_skills/hellfire.png"},
        {"talent.warlock.demonic_pact",                                "ui/icons/wow_skills/infernal_summon.png"},
        {"talent.warlock.chaos_cataclysm",                             "ui/icons/wow_skills/wow_chaos_bolt.png"},
        {"talent.warlock.rain_inferno",                                "ui/icons/wow_skills/hellfire.png"},
        {"talent.warlock.backdraft",                                   "ui/icons/wow_skills/infernal_summon.png"},
        {"talent.warlock.destruction_improved_rain_of_fire",           "ui/icons/class_skills/rain_of_fire.png"},
        {"talent.warlock.destruction_expertise",                       "ui/icons/wow_skills/wow_chaos_bolt.png"},
        {"talent.warlock.destruction_vigor",                           "ui/icons/talents/t_warlock_destro.png"},
        {"talent.warlock.destruction_grand_master",                    "ui/icons/wow_skills/wow_chaos_bolt.png"},
        {"talent.warlock.destruction_will",                            "ui/icons/talents/t_warlock_destro.png"},
        {"talent.warlock.shadowburn_key",                              "ui/icons/wow_skills/shadow_fissure.png"},
        // warlock · 恶魔学识
        {"talent.warlock.demonology_c3_t1",                            "ui/icons/class_skills/mind_blast.png"},
        {"talent.warlock.demonology_c3_t2",                            "ui/icons/class_skills/battle_roar.png"},
        {"talent.warlock.demonology_c3_t3",                            "ui/icons/class_skills/holy_heal_leaf.png"},
        {"talent.warlock.demonology_c3_t4",                            "ui/icons/class_skills/starfall.png"},
        {"talent.warlock.demonology_c3_t5",                            "ui/icons/wow_skills/execute.png"},
        {"talent.warlock.demonology_c3_t6",                            "ui/icons/class_skills/dispel_magic.png"},
        {"talent.warlock.demonology_spec",                             "ui/icons/wow_skills/infernal_summon.png"},
        {"talent.warlock.demonology_improved_summon_infernal",         "ui/icons/wow_skills/infernal_summon.png"},
        {"talent.warlock.demonology_focus",                            "ui/icons/wow_skills/infernal_summon.png"},
        {"talent.warlock.demonology_resolve",                          "ui/icons/wow_skills/infernal_summon.png"},
        {"talent.warlock.summon_infernal_mastery",                     "ui/icons/wow_skills/infernal_summon.png"},
        {"talent.warlock.demonology_improved_hellfire",                "ui/icons/wow_skills/hellfire.png"},
        {"talent.warlock.hellfire_adept",                              "ui/icons/wow_skills/infernal_summon.png"},
        {"talent.warlock.demonology_improved_death_coil",              "ui/icons/wow_skills/hellfire.png"},
        {"talent.warlock.demonology_expertise",                        "ui/icons/wow_skills/infernal_summon.png"},
        {"talent.warlock.demonology_vigor",                            "ui/icons/wow_skills/infernal_summon.png"},
        {"talent.warlock.demonology_grand_master",                     "ui/icons/wow_skills/infernal_summon.png"},
        {"talent.warlock.demonology_will",                             "ui/icons/wow_skills/infernal_summon.png"},
        {"talent.warlock.demonology_key",                              "ui/icons/wow_skills/metamorphosis.png"},
        // paladin · 惩戒
        {"talent.paladin.retribution_c3_t1",                           "ui/icons/hunter_skills/aimed_shot.png"},
        {"talent.paladin.retribution_c3_t2",                           "ui/icons/class_skills/battle_roar.png"},
        {"talent.paladin.retribution_c3_t3",                           "ui/icons/class_skills/shadowstep.png"},
        {"talent.paladin.retribution_c3_t4",                           "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.paladin.retribution_c3_t5",                           "ui/icons/wow_skills/execute.png"},
        {"talent.paladin.retribution_c3_t6",                           "ui/icons/hunter_skills/multi_shot.png"},
        {"talent.paladin.ret",                                         "ui/icons/talents/t_paladin_ret.png"},
        {"talent.paladin.retribution_improved_divine_storm",           "ui/icons/wow_skills/divine_storm.png"},
        {"talent.paladin.sanctified_judge",                            "ui/icons/class_skills/judgement.png"},
        {"talent.paladin.divine_tempest",                              "ui/icons/wow_skills/divine_storm.png"},
        {"talent.paladin.crusade_wings",                               "ui/icons/wow_skills/avenging_wings.png"},
        {"talent.paladin.judgement_wrath",                             "ui/icons/class_skills/judgement.png"},
        {"talent.paladin.art_of_war",                                  "ui/icons/wow_skills/avenging_wings.png"},
        {"talent.paladin.retribution_improved_judgement",              "ui/icons/class_skills/judgement.png"},
        {"talent.paladin.retribution_expertise",                       "ui/icons/wow_skills/divine_storm.png"},
        {"talent.paladin.retribution_vigor",                           "ui/icons/talents/t_paladin_ret.png"},
        {"talent.paladin.retribution_grand_master",                    "ui/icons/wow_skills/divine_storm.png"},
        {"talent.paladin.retribution_will",                            "ui/icons/talents/t_paladin_ret.png"},
        {"talent.paladin.wake_of_ashes_key",                           "ui/icons/class_skills/consecration.png"},
        // paladin · 防护
        {"talent.paladin.protection_c3_t1",                            "ui/icons/hunter_skills/aimed_shot.png"},
        {"talent.paladin.protection_c3_t2",                            "ui/icons/wow_skills/lay_on_hands.png"},
        {"talent.paladin.protection_c3_t3",                            "ui/icons/wow_skills/wow_bloodlust.png"},
        {"talent.paladin.protection_c3_t4",                            "ui/icons/wow_skills/avenging_wings.png"},
        {"talent.paladin.protection_c3_t5",                            "ui/icons/wow_skills/wow_shield_wall.png"},
        {"talent.paladin.protection_c3_t6",                            "ui/icons/wow_skills/execute.png"},
        {"talent.paladin.prot",                                        "ui/icons/talents/t_paladin_prot.png"},
        {"talent.paladin.protection_improved_hammer_of_justice",       "ui/icons/wow_skills/hammer_of_justice.png"},
        {"talent.paladin.devotion_guard",                              "ui/icons/class_skills/devotion_aura.png"},
        {"talent.paladin.hammer_wrath",                                "ui/icons/wow_skills/hammer_of_justice.png"},
        {"talent.paladin.ardent_defender",                             "ui/icons/wow_skills/lay_on_hands.png"},
        {"talent.paladin.hammer_justice_imp",                          "ui/icons/wow_skills/hammer_of_justice.png"},
        {"talent.paladin.grand_crusader",                              "ui/icons/class_skills/devotion_aura.png"},
        {"talent.paladin.protection_improved_lay_on_hands",            "ui/icons/wow_skills/lay_on_hands.png"},
        {"talent.paladin.protection_expertise",                        "ui/icons/wow_skills/hammer_of_justice.png"},
        {"talent.paladin.protection_vigor",                            "ui/icons/talents/t_paladin_prot.png"},
        {"talent.paladin.protection_grand_master",                     "ui/icons/wow_skills/hammer_of_justice.png"},
        {"talent.paladin.protection_will",                             "ui/icons/talents/t_paladin_prot.png"},
        {"talent.paladin.avengers_shield_key",                         "ui/icons/class_skills/power_word_shield.png"},
        // paladin · 神圣
        {"talent.paladin.holy_c3_t1",                                  "ui/icons/class_skills/evocation.png"},
        {"talent.paladin.holy_c3_t2",                                  "ui/icons/wow_skills/execute.png"},
        {"talent.paladin.holy_c3_t3",                                  "ui/icons/class_skills/mind_blast.png"},
        {"talent.paladin.holy_c3_t4",                                  "ui/icons/wow_skills/wow_shield_wall.png"},
        {"talent.paladin.holy_c3_t5",                                  "ui/icons/class_skills/evocation.png"},
        {"talent.paladin.holy_c3_t6",                                  "ui/icons/wow_skills/lay_on_hands.png"},
        {"talent.paladin.holy_spec",                                   "ui/icons/wow_skills/lay_on_hands.png"},
        {"talent.paladin.holy_improved_lay_on_hands",                  "ui/icons/wow_skills/lay_on_hands.png"},
        {"talent.paladin.holy_focus",                                  "ui/icons/wow_skills/lay_on_hands.png"},
        {"talent.paladin.holy_resolve",                                "ui/icons/wow_skills/lay_on_hands.png"},
        {"talent.paladin.lay_on_hands_mastery",                        "ui/icons/wow_skills/lay_on_hands.png"},
        {"talent.paladin.holy_improved_devotion_aura",                 "ui/icons/class_skills/devotion_aura.png"},
        {"talent.paladin.devotion_aura_adept",                         "ui/icons/wow_skills/lay_on_hands.png"},
        {"talent.paladin.holy_improved_judgement",                     "ui/icons/class_skills/devotion_aura.png"},
        {"talent.paladin.holy_expertise",                              "ui/icons/wow_skills/lay_on_hands.png"},
        {"talent.paladin.holy_vigor",                                  "ui/icons/wow_skills/lay_on_hands.png"},
        {"talent.paladin.holy_grand_master",                           "ui/icons/wow_skills/lay_on_hands.png"},
        {"talent.paladin.holy_will",                                   "ui/icons/wow_skills/lay_on_hands.png"},
        {"talent.paladin.holy_key",                                    "ui/icons/class_skills/holy_nova.png"},
        // druid · 平衡
        {"talent.druid.balance_c3_t1",                                 "ui/icons/class_skills/mind_blast.png"},
        {"talent.druid.balance_c3_t2",                                 "ui/icons/class_skills/battle_roar.png"},
        {"talent.druid.balance_c3_t3",                                 "ui/icons/class_skills/holy_heal_leaf.png"},
        {"talent.druid.balance_c3_t4",                                 "ui/icons/class_skills/starfall.png"},
        {"talent.druid.balance_c3_t5",                                 "ui/icons/wow_skills/execute.png"},
        {"talent.druid.balance_c3_t6",                                 "ui/icons/class_skills/dispel_magic.png"},
        {"talent.druid.bal",                                           "ui/icons/talents/t_druid_bal.png"},
        {"talent.druid.balance_improved_starfall",                     "ui/icons/class_skills/starfall.png"},
        {"talent.druid.moonkin_fury",                                  "ui/icons/class_skills/moonfire.png"},
        {"talent.druid.gale_winds",                                    "ui/icons/wow_skills/typhoon.png"},
        {"talent.druid.astral_starfall",                               "ui/icons/class_skills/starfall.png"},
        {"talent.druid.lunar_beam",                                    "ui/icons/class_skills/moonfire.png"},
        {"talent.druid.eclipse_mastery",                               "ui/icons/wow_skills/typhoon.png"},
        {"talent.druid.balance_improved_moonfire",                     "ui/icons/class_skills/moonfire.png"},
        {"talent.druid.balance_expertise",                             "ui/icons/class_skills/starfall.png"},
        {"talent.druid.balance_vigor",                                 "ui/icons/talents/t_druid_bal.png"},
        {"talent.druid.balance_grand_master",                          "ui/icons/class_skills/starfall.png"},
        {"talent.druid.balance_will",                                  "ui/icons/talents/t_druid_bal.png"},
        {"talent.druid.starsurge_key",                                 "ui/icons/class_skills/super_nova.png"},
        // druid · 恢复
        {"talent.druid.restoration_c3_t1",                             "ui/icons/class_skills/evocation.png"},
        {"talent.druid.restoration_c3_t2",                             "ui/icons/wow_skills/execute.png"},
        {"talent.druid.restoration_c3_t3",                             "ui/icons/class_skills/mind_blast.png"},
        {"talent.druid.restoration_c3_t4",                             "ui/icons/wow_skills/wow_shield_wall.png"},
        {"talent.druid.restoration_c3_t5",                             "ui/icons/class_skills/evocation.png"},
        {"talent.druid.restoration_c3_t6",                             "ui/icons/wow_skills/lay_on_hands.png"},
        {"talent.druid.rest",                                          "ui/icons/talents/t_druid_rest.png"},
        {"talent.druid.restoration_improved_tranquility",              "ui/icons/wow_skills/tranquility.png"},
        {"talent.druid.living_seed",                                   "ui/icons/class_skills/holy_heal_leaf.png"},
        {"talent.druid.ancient_bark",                                  "ui/icons/wow_skills/summon_treants.png"},
        {"talent.druid.tranquil_spirit",                               "ui/icons/wow_skills/tranquility.png"},
        {"talent.druid.grove_guardians",                               "ui/icons/wow_skills/summon_treants.png"},
        {"talent.druid.tree_of_life",                                  "ui/icons/class_skills/holy_heal_leaf.png"},
        {"talent.druid.restoration_improved_force_of_nature",          "ui/icons/wow_skills/summon_treants.png"},
        {"talent.druid.restoration_expertise",                         "ui/icons/wow_skills/tranquility.png"},
        {"talent.druid.restoration_vigor",                             "ui/icons/talents/t_druid_rest.png"},
        {"talent.druid.restoration_grand_master",                      "ui/icons/wow_skills/tranquility.png"},
        {"talent.druid.restoration_will",                              "ui/icons/talents/t_druid_rest.png"},
        {"talent.druid.wild_growth_key",                               "ui/icons/class_skills/holy_heal_leaf.png"},
        // druid · 野性
        {"talent.druid.feral_c3_t1",                                   "ui/icons/hunter_skills/aimed_shot.png"},
        {"talent.druid.feral_c3_t2",                                   "ui/icons/class_skills/battle_roar.png"},
        {"talent.druid.feral_c3_t3",                                   "ui/icons/wow_skills/vanish.png"},
        {"talent.druid.feral_c3_t4",                                   "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.druid.feral_c3_t5",                                   "ui/icons/wow_skills/execute.png"},
        {"talent.druid.feral_c3_t6",                                   "ui/icons/hunter_skills/multi_shot.png"},
        {"talent.druid.feral_spec",                                    "ui/icons/class_skills/entangling_roots.png"},
        {"talent.druid.feral_improved_entangling_roots",               "ui/icons/class_skills/entangling_roots.png"},
        {"talent.druid.feral_focus",                                   "ui/icons/class_skills/entangling_roots.png"},
        {"talent.druid.feral_resolve",                                 "ui/icons/class_skills/entangling_roots.png"},
        {"talent.druid.entangling_roots_mastery",                      "ui/icons/class_skills/entangling_roots.png"},
        {"talent.druid.feral_improved_moonfire",                       "ui/icons/class_skills/moonfire.png"},
        {"talent.druid.moonfire_adept",                                "ui/icons/class_skills/entangling_roots.png"},
        {"talent.druid.feral_improved_typhoon",                        "ui/icons/class_skills/moonfire.png"},
        {"talent.druid.feral_expertise",                               "ui/icons/class_skills/entangling_roots.png"},
        {"talent.druid.feral_vigor",                                   "ui/icons/class_skills/entangling_roots.png"},
        {"talent.druid.feral_grand_master",                            "ui/icons/class_skills/entangling_roots.png"},
        {"talent.druid.feral_will",                                    "ui/icons/class_skills/entangling_roots.png"},
        {"talent.druid.feral_key",                                     "ui/icons/wow_skills/summon_wolves.png"},
        // shaman · 元素
        {"talent.shaman.elemental_c3_t1",                              "ui/icons/class_skills/mind_blast.png"},
        {"talent.shaman.elemental_c3_t2",                              "ui/icons/class_skills/battle_roar.png"},
        {"talent.shaman.elemental_c3_t3",                              "ui/icons/class_skills/holy_heal_leaf.png"},
        {"talent.shaman.elemental_c3_t4",                              "ui/icons/class_skills/starfall.png"},
        {"talent.shaman.elemental_c3_t5",                              "ui/icons/wow_skills/execute.png"},
        {"talent.shaman.elemental_c3_t6",                              "ui/icons/class_skills/dispel_magic.png"},
        {"talent.shaman.elem",                                         "ui/icons/talents/t_shaman_elem.png"},
        {"talent.shaman.elemental_improved_earthquake",                "ui/icons/wow_skills/earthquake.png"},
        {"talent.shaman.lightning_echo",                               "ui/icons/class_skills/chain_lightning.png"},
        {"talent.shaman.molten_surge",                                 "ui/icons/wow_skills/lava_surge.png"},
        {"talent.shaman.earthshaker",                                  "ui/icons/wow_skills/earthquake.png"},
        {"talent.shaman.overload_bolt",                                "ui/icons/class_skills/chain_lightning.png"},
        {"talent.shaman.elemental_mastery",                            "ui/icons/wow_skills/lava_surge.png"},
        {"talent.shaman.elemental_improved_chain_lightning",           "ui/icons/class_skills/chain_lightning.png"},
        {"talent.shaman.elemental_expertise",                          "ui/icons/wow_skills/earthquake.png"},
        {"talent.shaman.elemental_vigor",                              "ui/icons/talents/t_shaman_elem.png"},
        {"talent.shaman.elemental_grand_master",                       "ui/icons/wow_skills/earthquake.png"},
        {"talent.shaman.elemental_will",                               "ui/icons/talents/t_shaman_elem.png"},
        {"talent.shaman.stormkeeper_key",                              "ui/icons/wow_skills/vashj_lightning_chain.png"},
        // shaman · 增强
        {"talent.shaman.enhancement_c3_t1",                            "ui/icons/hunter_skills/aimed_shot.png"},
        {"talent.shaman.enhancement_c3_t2",                            "ui/icons/class_skills/battle_roar.png"},
        {"talent.shaman.enhancement_c3_t3",                            "ui/icons/class_skills/shadowstep.png"},
        {"talent.shaman.enhancement_c3_t4",                            "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.shaman.enhancement_c3_t5",                            "ui/icons/wow_skills/execute.png"},
        {"talent.shaman.enhancement_c3_t6",                            "ui/icons/hunter_skills/multi_shot.png"},
        {"talent.shaman.enh",                                          "ui/icons/talents/t_shaman_enh.png"},
        {"talent.shaman.enhancement_improved_bloodlust",               "ui/icons/wow_skills/wow_bloodlust.png"},
        {"talent.shaman.feral_spirit",                                 "ui/icons/wow_skills/summon_wolves.png"},
        {"talent.shaman.frostbrand_fury",                              "ui/icons/class_skills/frost_shock.png"},
        {"talent.shaman.ancestral_bloodlust",                          "ui/icons/wow_skills/wow_bloodlust.png"},
        {"talent.shaman.maelstrom_weapon",                             "ui/icons/class_skills/frost_shock.png"},
        {"talent.shaman.stormstrike_mastery",                          "ui/icons/wow_skills/wow_bloodlust.png"},
        {"talent.shaman.enhancement_improved_feral_spirit",            "ui/icons/wow_skills/summon_wolves.png"},
        {"talent.shaman.enhancement_expertise",                        "ui/icons/wow_skills/wow_bloodlust.png"},
        {"talent.shaman.enhancement_vigor",                            "ui/icons/talents/t_shaman_enh.png"},
        {"talent.shaman.enhancement_grand_master",                     "ui/icons/wow_skills/wow_bloodlust.png"},
        {"talent.shaman.enhancement_will",                             "ui/icons/talents/t_shaman_enh.png"},
        {"talent.shaman.crash_lightning_key",                          "ui/icons/class_skills/thunder_clap.png"},
        // shaman · 恢复
        {"talent.shaman.restoration_c3_t1",                            "ui/icons/class_skills/evocation.png"},
        {"talent.shaman.restoration_c3_t2",                            "ui/icons/wow_skills/execute.png"},
        {"talent.shaman.restoration_c3_t3",                            "ui/icons/class_skills/mind_blast.png"},
        {"talent.shaman.restoration_c3_t4",                            "ui/icons/wow_skills/wow_shield_wall.png"},
        {"talent.shaman.restoration_c3_t5",                            "ui/icons/class_skills/evocation.png"},
        {"talent.shaman.restoration_c3_t6",                            "ui/icons/wow_skills/lay_on_hands.png"},
        {"talent.shaman.restoration_spec",                             "ui/icons/wow_skills/healing_rain.png"},
        {"talent.shaman.restoration_improved_healing_rain",            "ui/icons/wow_skills/healing_rain.png"},
        {"talent.shaman.restoration_focus",                            "ui/icons/wow_skills/healing_rain.png"},
        {"talent.shaman.restoration_resolve",                          "ui/icons/wow_skills/healing_rain.png"},
        {"talent.shaman.healing_rain_mastery",                         "ui/icons/wow_skills/healing_rain.png"},
        {"talent.shaman.restoration_improved_bloodlust",               "ui/icons/wow_skills/wow_bloodlust.png"},
        {"talent.shaman.bloodlust_adept",                              "ui/icons/wow_skills/healing_rain.png"},
        {"talent.shaman.restoration_improved_chain_lightning",         "ui/icons/wow_skills/wow_bloodlust.png"},
        {"talent.shaman.restoration_expertise",                        "ui/icons/wow_skills/healing_rain.png"},
        {"talent.shaman.restoration_vigor",                            "ui/icons/wow_skills/healing_rain.png"},
        {"talent.shaman.restoration_grand_master",                     "ui/icons/wow_skills/healing_rain.png"},
        {"talent.shaman.restoration_will",                             "ui/icons/wow_skills/healing_rain.png"},
        {"talent.shaman.restoration_key",                              "ui/icons/wow_skills/tranquility.png"},
        // hunter · 射击
        {"talent.hunter.marksmanship_c3_t1",                           "ui/icons/hunter_skills/aimed_shot.png"},
        {"talent.hunter.marksmanship_c3_t2",                           "ui/icons/class_skills/battle_roar.png"},
        {"talent.hunter.marksmanship_c3_t3",                           "ui/icons/wow_skills/vanish.png"},
        {"talent.hunter.marksmanship_c3_t4",                           "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.hunter.marksmanship_c3_t5",                           "ui/icons/wow_skills/execute.png"},
        {"talent.hunter.marksmanship_c3_t6",                           "ui/icons/hunter_skills/multi_shot.png"},
        {"talent.hunter.marksmanship",                                 "ui/icons/talents/t_hunter_mm.png"},
        {"talent.hunter.marksmanship_improved_aimed_shot",             "ui/icons/hunter_skills/aimed_shot.png"},
        {"talent.hunter.sniper_training",                              "ui/icons/hunter_skills/aimed_shot.png"},
        {"talent.hunter.barrage_volley",                               "ui/icons/hunter_skills/multi_shot.png"},
        {"talent.hunter.trueshot_aura",                                "ui/icons/hunter_skills/disengage.png"},
        {"talent.hunter.trick_shots",                                  "ui/icons/hunter_skills/multi_shot.png"},
        {"talent.hunter.lock_and_load",                                "ui/icons/hunter_skills/aimed_shot.png"},
        {"talent.hunter.marksmanship_improved_multi_shot_volley",      "ui/icons/hunter_skills/multi_shot.png"},
        {"talent.hunter.marksmanship_expertise",                       "ui/icons/hunter_skills/aimed_shot.png"},
        {"talent.hunter.marksmanship_vigor",                           "ui/icons/talents/t_hunter_mm.png"},
        {"talent.hunter.marksmanship_grand_master",                    "ui/icons/hunter_skills/aimed_shot.png"},
        {"talent.hunter.marksmanship_will",                            "ui/icons/talents/t_hunter_mm.png"},
        {"talent.hunter.rapid_volley_key",                             "ui/icons/wow_skills/frost_bolt_volley.png"},
        // hunter · 野兽控制
        {"talent.hunter.beast_mastery_c3_t1",                          "ui/icons/hunter_skills/aimed_shot.png"},
        {"talent.hunter.beast_mastery_c3_t2",                          "ui/icons/class_skills/battle_roar.png"},
        {"talent.hunter.beast_mastery_c3_t3",                          "ui/icons/wow_skills/vanish.png"},
        {"talent.hunter.beast_mastery_c3_t4",                          "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.hunter.beast_mastery_c3_t5",                          "ui/icons/wow_skills/execute.png"},
        {"talent.hunter.beast_mastery_c3_t6",                          "ui/icons/hunter_skills/multi_shot.png"},
        {"talent.hunter.beast_mastery",                                "ui/icons/talents/t_hunter_bm.png"},
        {"talent.hunter.beast_mastery_improved_call_beast_companion",  "ui/icons/hunter_skills/call_pet.png"},
        {"talent.hunter.alpha_bond",                                   "ui/icons/hunter_skills/call_pet.png"},
        {"talent.hunter.frost_hunter",                                 "ui/icons/hunter_skills/freezing_trap.png"},
        {"talent.hunter.primal_wrath",                                 "ui/icons/hunter_skills/bestial_wrath.png"},
        {"talent.hunter.frost_trap_mastery",                           "ui/icons/hunter_skills/freezing_trap.png"},
        {"talent.hunter.killer_instinct",                              "ui/icons/hunter_skills/call_pet.png"},
        {"talent.hunter.beast_mastery_improved_bestial_wrath",         "ui/icons/hunter_skills/bestial_wrath.png"},
        {"talent.hunter.beast_mastery_expertise",                      "ui/icons/hunter_skills/call_pet.png"},
        {"talent.hunter.beast_mastery_vigor",                          "ui/icons/talents/t_hunter_bm.png"},
        {"talent.hunter.beast_mastery_grand_master",                   "ui/icons/hunter_skills/call_pet.png"},
        {"talent.hunter.beast_mastery_will",                           "ui/icons/talents/t_hunter_bm.png"},
        {"talent.hunter.stampede_key",                                 "ui/icons/wow_skills/summon_wolves.png"},
        // hunter · 生存
        {"talent.hunter.survival_c3_t1",                               "ui/icons/hunter_skills/aimed_shot.png"},
        {"talent.hunter.survival_c3_t2",                               "ui/icons/class_skills/battle_roar.png"},
        {"talent.hunter.survival_c3_t3",                               "ui/icons/wow_skills/vanish.png"},
        {"talent.hunter.survival_c3_t4",                               "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.hunter.survival_c3_t5",                               "ui/icons/wow_skills/execute.png"},
        {"talent.hunter.survival_c3_t6",                               "ui/icons/hunter_skills/multi_shot.png"},
        {"talent.hunter.survival_spec",                                "ui/icons/hunter_skills/freezing_trap.png"},
        {"talent.hunter.survival_improved_freezing_trap",              "ui/icons/hunter_skills/freezing_trap.png"},
        {"talent.hunter.survival_focus",                               "ui/icons/hunter_skills/freezing_trap.png"},
        {"talent.hunter.survival_resolve",                             "ui/icons/hunter_skills/freezing_trap.png"},
        {"talent.hunter.freezing_trap_mastery",                        "ui/icons/hunter_skills/freezing_trap.png"},
        {"talent.hunter.survival_improved_disengage",                  "ui/icons/hunter_skills/disengage.png"},
        {"talent.hunter.disengage_adept",                              "ui/icons/hunter_skills/freezing_trap.png"},
        {"talent.hunter.survival_improved_aimed_shot",                 "ui/icons/hunter_skills/disengage.png"},
        {"talent.hunter.survival_expertise",                           "ui/icons/hunter_skills/freezing_trap.png"},
        {"talent.hunter.survival_vigor",                               "ui/icons/hunter_skills/freezing_trap.png"},
        {"talent.hunter.survival_grand_master",                        "ui/icons/hunter_skills/freezing_trap.png"},
        {"talent.hunter.survival_will",                                "ui/icons/hunter_skills/freezing_trap.png"},
        {"talent.hunter.survival_key",                                 "ui/icons/class_skills/fire_storm.png"},
        // Universal Talents
        {"talent.base.fortitude_c3_t1",                                "ui/icons/hunter_skills/aimed_shot.png"},
        {"talent.base.fortitude_c3_t2",                                "ui/icons/wow_skills/lay_on_hands.png"},
        {"talent.base.fortitude_c3_t3",                                "ui/icons/wow_skills/wow_bloodlust.png"},
        {"talent.base.fortitude_c3_t4",                                "ui/icons/wow_skills/avenging_wings.png"},
        {"talent.base.fortitude_c3_t5",                                "ui/icons/wow_skills/wow_shield_wall.png"},
        {"talent.base.fortitude_c3_t6",                                "ui/icons/wow_skills/execute.png"},
        {"talent.base.vitality",                                       "ui/icons/class_skills/battle_roar.png"},
        {"talent.base.fortitude_improved_shield_wall",                 "ui/icons/wow_skills/wow_shield_wall.png"},
        {"talent.base.iron_wall",                                      "ui/icons/wow_skills/wow_shield_wall.png"},
        {"talent.base.unyielding_spirit",                              "ui/icons/class_skills/devotion_aura.png"},
        {"talent.base.immortal_bastion",                               "ui/icons/class_skills/devotion_aura.png"},
        {"talent.base.battle_hardened",                                "ui/icons/wow_skills/lay_on_hands.png"},
        {"talent.base.fortress_mastery",                               "ui/icons/wow_skills/wow_shield_wall.png"},
        {"talent.base.fortitude_improved_power_word_shield",           "ui/icons/class_skills/power_word_shield.png"},
        {"talent.base.fortitude_expertise",                            "ui/icons/wow_skills/wow_shield_wall.png"},
        {"talent.base.fortitude_vigor",                                "ui/icons/wow_skills/wow_shield_wall.png"},
        {"talent.base.fortitude_grand_master",                         "ui/icons/wow_skills/wow_shield_wall.png"},
        {"talent.base.fortitude_will",                                 "ui/icons/wow_skills/wow_shield_wall.png"},
        {"talent.base.titan_fortress_key",                             "ui/icons/talents/t_warrior_prot.png"},
        {"talent.base.prowess_c3_t1",                                  "ui/icons/hunter_skills/aimed_shot.png"},
        {"talent.base.prowess_c3_t2",                                  "ui/icons/class_skills/battle_roar.png"},
        {"talent.base.prowess_c3_t3",                                  "ui/icons/class_skills/shadowstep.png"},
        {"talent.base.prowess_c3_t4",                                  "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.base.prowess_c3_t5",                                  "ui/icons/wow_skills/execute.png"},
        {"talent.base.prowess_c3_t6",                                  "ui/icons/hunter_skills/multi_shot.png"},
        {"talent.base.blade_mastery",                                  "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.base.prowess_improved_mortal_strike",                 "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.base.fatal_strike",                                   "ui/icons/wow_skills/execute.png"},
        {"talent.base.keen_precision",                                 "ui/icons/hunter_skills/aimed_shot.png"},
        {"talent.base.phantom_reflex",                                 "ui/icons/class_skills/shadowstep.png"},
        {"talent.base.relentless_assault",                             "ui/icons/wow_skills/bladestorm.png"},
        {"talent.base.war_tempo",                                      "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.base.prowess_improved_venom_fan_of_knives",           "ui/icons/class_skills/fan_of_knives.png"},
        {"talent.base.prowess_expertise",                              "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.base.prowess_vigor",                                  "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.base.prowess_grand_master",                           "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.base.prowess_will",                                   "ui/icons/wow_skills/mortal_strike.png"},
        {"talent.base.warlord_cleave_key",                             "ui/icons/talents/t_warrior_arms.png"},
        {"talent.base.arcana_c3_t1",                                   "ui/icons/class_skills/mind_blast.png"},
        {"talent.base.arcana_c3_t2",                                   "ui/icons/class_skills/battle_roar.png"},
        {"talent.base.arcana_c3_t3",                                   "ui/icons/class_skills/holy_heal_leaf.png"},
        {"talent.base.arcana_c3_t4",                                   "ui/icons/class_skills/starfall.png"},
        {"talent.base.arcana_c3_t5",                                   "ui/icons/wow_skills/execute.png"},
        {"talent.base.arcana_c3_t6",                                   "ui/icons/class_skills/dispel_magic.png"},
        {"talent.base.arcane_mind",                                    "ui/icons/class_skills/evocation.png"},
        {"talent.base.arcana_improved_frostbolt",                      "ui/icons/wow_skills/frostbolt.png"},
        {"talent.base.frost_mastery",                                  "ui/icons/class_skills/frost_nova.png"},
        {"talent.base.mana_attunement",                                "ui/icons/class_skills/evocation.png"},
        {"talent.base.archmage_spirit",                                "ui/icons/wow_skills/arcane_explosion.png"},
        {"talent.base.spell_efficiency",                               "ui/icons/class_skills/evocation.png"},
        {"talent.base.arcane_surge",                                   "ui/icons/class_skills/evocation.png"},
        {"talent.base.arcana_improved_pyroblast",                      "ui/icons/wow_skills/pyroblast.png"},
        {"talent.base.arcana_expertise",                               "ui/icons/wow_skills/frostbolt.png"},
        {"talent.base.arcana_vigor",                                   "ui/icons/wow_skills/frostbolt.png"},
        {"talent.base.arcana_grand_master",                            "ui/icons/wow_skills/frostbolt.png"},
        {"talent.base.arcana_will",                                    "ui/icons/wow_skills/frostbolt.png"},
        {"talent.base.arcane_singularity_key",                         "ui/icons/wow_skills/arcane_explosion.png"},
    };

    // Dedicated per-talent icons generated into ui/icons/talents/unique/ (take priority over shared legacy mappings).
    if (talentId.starts_with("talent.")) {
        std::string uniqueTail(talentId.substr(7));
        std::replace(uniqueTail.begin(), uniqueTail.end(), '.', '_');
        std::string uniquePath = "ui/icons/talents/unique/t_" + uniqueTail + ".png";
        if (archive_.getFile(uniquePath)) return uniquePath;
    }
    if (auto it = kTalentIcons.find(talentId); it != kTalentIcons.end()) {
        std::string p(it->second);
        if (archive_.getFile(p)) return p;
    }
    // Heuristic fallback: talent.<cls>.<spec> -> ui/icons/talents/t_<cls>_<spec>.png
    if (talentId.starts_with("talent.")) {
        std::string tail(talentId.substr(7));
        std::replace(tail.begin(), tail.end(), '.', '_');
        std::string cand = "ui/icons/talents/t_" + tail + ".png";
        if (archive_.getFile(cand)) return cand;
    }
    return {};
}

std::string HdArtPack::resolveVfxSheetPath(std::string_view vfxKind) const {
    std::string p = "textures/fx/" + std::string(vfxKind) + "_sheet.png";
    if (archive_.getFile(p)) return p;
    if (vfxKind == "counterspell") {
        std::string alt = "textures/fx/dispel_magic_sheet.png";
        if (archive_.getFile(alt)) return alt;
    }
    return {};
}

} // namespace wce
