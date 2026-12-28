#include "increation/landmark_mesh.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace increation {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

struct ColorE {
    uint8_t r{200};
    uint8_t g{185};
    uint8_t b{160};
    uint8_t emissive{0}; // 0..255 emissive boost unpacked in fs_world

    [[nodiscard]] constexpr uint32_t pack() const noexcept {
        return static_cast<uint32_t>(r) |
               (static_cast<uint32_t>(g) << 8u) |
               (static_cast<uint32_t>(b) << 16u) |
               (static_cast<uint32_t>(emissive) << 24u);
    }
};

struct V3 {
    float x{0.0f};
    float y{0.0f};
    float z{0.0f};
};

[[nodiscard]] inline V3 operator+(V3 a, V3 b) noexcept { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
[[nodiscard]] inline V3 operator-(V3 a, V3 b) noexcept { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
[[nodiscard]] inline V3 operator*(V3 a, float s) noexcept { return {a.x * s, a.y * s, a.z * s}; }

[[nodiscard]] inline V3 cross(V3 a, V3 b) noexcept {
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x
    };
}

[[nodiscard]] inline V3 normalize(V3 v) noexcept {
    const float len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (len < 1e-6f) return {0.0f, 1.0f, 0.0f};
    return {v.x / len, v.y / len, v.z / len};
}

[[nodiscard]] inline V3 rotateY(V3 p, float yaw) noexcept {
    if (std::abs(yaw) < 1e-5f) return p;
    const float c = std::cos(yaw);
    const float s = std::sin(yaw);
    return {p.x * c - p.z * s, p.y, p.x * s + p.z * c};
}

// Deterministic lightweight PRNG for per-city architectural variety
struct MiniRng {
    uint32_t state{0x9E3779B9u};

    explicit MiniRng(uint32_t seed) noexcept : state(seed ? seed : 0x9E3779B9u) {}

    uint32_t nextU32() noexcept {
        uint32_t x = state;
        x ^= x << 13u;
        x ^= x >> 17u;
        x ^= x << 5u;
        state = x;
        return x;
    }

    float nextFloat(float lo = 0.0f, float hi = 1.0f) noexcept {
        const float t = static_cast<float>(nextU32() & 0x00FFFFFFu) / 16777215.0f;
        return lo + (hi - lo) * t;
    }
};

[[nodiscard]] inline ColorE shadeColor(ColorE c, float mult) noexcept {
    auto clampU8 = [](float v) noexcept -> uint8_t {
        return static_cast<uint8_t>(std::clamp(std::round(v), 0.0f, 255.0f));
    };
    return {
        clampU8(static_cast<float>(c.r) * mult),
        clampU8(static_cast<float>(c.g) * mult),
        clampU8(static_cast<float>(c.b) * mult),
        c.emissive
    };
}

// Procedural flat-shaded 3D primitive emitter writing directly into ChartVertex
struct MeshBuilder {
    std::vector<eatscharted::ChartVertex>& out;
    float originX{0.0f};
    float originY{0.0f};
    float originZ{0.0f};
    float scale{1.0f};
    float aoHeightRef{3.5f};

    void pushTri(V3 a, V3 b, V3 c, ColorE col) {
        const V3 n = normalize(cross(b - a, c - a));
        const uint32_t packed = col.pack();
        const V3 pts[3] = {a, b, c};
        for (int i = 0; i < 3; ++i) {
            eatscharted::ChartVertex v{};
            v.pos[0] = originX + pts[i].x * scale;
            v.pos[1] = originY + pts[i].y * scale;
            v.pos[2] = originZ + pts[i].z * scale;
            v.sdfCoast = 10.0f;
            v.normal[0] = n.x;
            v.normal[1] = n.y;
            v.normal[2] = n.z;
            v.sdfRoad = 100.0f;
            v.sdfRiver = 100.0f;
            // Normalized local height stored in biomeBlend (in.sdfs.w) for base contact AO
            v.biomeBlend = std::clamp((pts[i].y + 0.15f) / aoHeightRef, 0.0f, 1.0f);
            v.packedBiomes = packed;
            v.flags = eatscharted::ChartFlags::IsLandmarkMesh;
            out.push_back(v);
        }
    }

    // Quad wound CCW when viewed from outside: p0 -> p1 -> p2 -> p3
    void pushQuad(V3 p0, V3 p1, V3 p2, V3 p3, ColorE col) {
        pushTri(p0, p1, p2, col);
        pushTri(p0, p2, p3, col);
    }

    // Tapered box / frustum (bx, bz at bottom y0; tx, tz at top y0 + sy), optional yaw
    void addTaperedBox(float cx, float y0, float cz,
                       float bx, float bz, float tx, float tz, float sy,
                       ColorE col, float yaw = 0.0f, bool includeBottom = false) {
        const float hbx = bx * 0.5f, hbz = bz * 0.5f;
        const float htx = tx * 0.5f, htz = tz * 0.5f;
        const float y1 = y0 + sy;
        const V3 center{cx, 0.0f, cz};

        auto xf = [&](float lx, float ly, float lz) noexcept -> V3 {
            const V3 r = rotateY({lx, ly, lz}, yaw);
            return {center.x + r.x, ly, center.z + r.z};
        };

        const V3 b0 = xf(-hbx, y0, -hbz);
        const V3 b1 = xf(+hbx, y0, -hbz);
        const V3 b2 = xf(+hbx, y0, +hbz);
        const V3 b3 = xf(-hbx, y0, +hbz);

        const V3 t0 = xf(-htx, y1, -htz);
        const V3 t1 = xf(+htx, y1, -htz);
        const V3 t2 = xf(+htx, y1, +htz);
        const V3 t3 = xf(-htx, y1, +htz);

        // Top face (+Y)
        pushQuad(t0, t3, t2, t1, col);
        // Side faces (outward normals)
        pushQuad(b0, b1, t1, t0, col); // -Z
        pushQuad(b1, b2, t2, t1, col); // +X
        pushQuad(b2, b3, t3, t2, col); // +Z
        pushQuad(b3, b0, t0, t3, col); // -X
        if (includeBottom) {
            pushQuad(b0, b1, b2, b3, col);
        }
    }

    void addBox(float cx, float y0, float cz, float sx, float sy, float sz,
                ColorE col, float yaw = 0.0f) {
        addTaperedBox(cx, y0, cz, sx, sz, sx, sz, sy, col, yaw, false);
    }

    void addPyramid(float cx, float y0, float cz, float bx, float bz, float height,
                    ColorE col, float yaw = 0.0f) {
        const float hx = bx * 0.5f;
        const float hz = bz * 0.5f;
        auto xf = [&](float lx, float ly, float lz) noexcept -> V3 {
            const V3 r = rotateY({lx, ly, lz}, yaw);
            return {cx + r.x, ly, cz + r.z};
        };
        const V3 b0 = xf(-hx, y0, -hz);
        const V3 b1 = xf(+hx, y0, -hz);
        const V3 b2 = xf(+hx, y0, +hz);
        const V3 b3 = xf(-hx, y0, +hz);
        const V3 apex = xf(0.0f, y0 + height, 0.0f);

        pushTri(b0, b1, apex, col);
        pushTri(b1, b2, apex, col);
        pushTri(b2, b3, apex, col);
        pushTri(b3, b0, apex, col);
    }

    void addGabledHouse(float cx, float y0, float cz,
                        float sx, float wallH, float sz, float roofH,
                        ColorE wallCol, ColorE roofCol, float yaw = 0.0f) {
        addBox(cx, y0, cz, sx, wallH, sz, wallCol, yaw);

        // Overhanging pitched roof along X ridge
        const float rx = sx * 0.54f;
        const float rz = sz * 0.56f;
        const float yRoof = y0 + wallH;
        const float yRidge = yRoof + roofH;

        auto xf = [&](float lx, float ly, float lz) noexcept -> V3 {
            const V3 r = rotateY({lx, ly, lz}, yaw);
            return {cx + r.x, ly, cz + r.z};
        };

        const V3 c0 = xf(-rx, yRoof, -rz);
        const V3 c1 = xf(+rx, yRoof, -rz);
        const V3 c2 = xf(+rx, yRoof, +rz);
        const V3 c3 = xf(-rx, yRoof, +rz);
        const V3 rL = xf(-rx, yRidge, 0.0f);
        const V3 rR = xf(+rx, yRidge, 0.0f);

        // Two roof slopes
        pushQuad(c0, c1, rR, rL, roofCol); // -Z slope
        pushQuad(c2, c3, rL, rR, roofCol); // +Z slope
        // Two gable ends
        pushTri(c1, c2, rR, wallCol);
        pushTri(c3, c0, rL, wallCol);
    }

    // Cylinder / cone / prism (radiusTop = 0 makes a cone)
    void addPrism(float cx, float y0, float cz,
                  float rBot, float rTop, float height, int sides,
                  ColorE col, float yaw = 0.0f, bool capTop = true) {
        const float y1 = y0 + height;
        for (int i = 0; i < sides; ++i) {
            const float a0 = yaw + kTwoPi * static_cast<float>(i) / static_cast<float>(sides);
            const float a1 = yaw + kTwoPi * static_cast<float>(i + 1) / static_cast<float>(sides);
            const float c0 = std::cos(a0), s0 = std::sin(a0);
            const float c1 = std::cos(a1), s1 = std::sin(a1);

            const V3 b0{cx + rBot * c0, y0, cz + rBot * s0};
            const V3 b1{cx + rBot * c1, y0, cz + rBot * s1};

            if (rTop < 1e-4f) {
                const V3 apex{cx, y1, cz};
                pushTri(b1, b0, apex, col);
            } else {
                const V3 t0{cx + rTop * c0, y1, cz + rTop * s0};
                const V3 t1{cx + rTop * c1, y1, cz + rTop * s1};
                pushQuad(b1, b0, t0, t1, col);
                if (capTop) {
                    const V3 topC{cx, y1, cz};
                    pushTri(topC, t1, t0, col);
                }
            }
        }
    }

    void addDome(float cx, float y0, float cz,
                 float radius, float height, int sides, int rings, ColorE col) {
        for (int r = 0; r < rings; ++r) {
            const float phi0 = (kPi * 0.5f) * static_cast<float>(r) / static_cast<float>(rings);
            const float phi1 = (kPi * 0.5f) * static_cast<float>(r + 1) / static_cast<float>(rings);
            const float rad0 = radius * std::cos(phi0);
            const float rad1 = radius * std::cos(phi1);
            const float yy0 = y0 + height * std::sin(phi0);
            const float yy1 = y0 + height * std::sin(phi1);

            for (int i = 0; i < sides; ++i) {
                const float a0 = kTwoPi * static_cast<float>(i) / static_cast<float>(sides);
                const float a1 = kTwoPi * static_cast<float>(i + 1) / static_cast<float>(sides);
                const float c0 = std::cos(a0), s0 = std::sin(a0);
                const float c1 = std::cos(a1), s1 = std::sin(a1);

                const V3 p0{cx + rad0 * c0, yy0, cz + rad0 * s0};
                const V3 p1{cx + rad0 * c1, yy0, cz + rad0 * s1};

                if (r == rings - 1) {
                    const V3 apex{cx, y0 + height, cz};
                    pushTri(p1, p0, apex, col);
                } else {
                    const V3 q0{cx + rad1 * c0, yy1, cz + rad1 * s0};
                    const V3 q1{cx + rad1 * c1, yy1, cz + rad1 * s1};
                    pushQuad(p1, p0, q0, q1, col);
                }
            }
        }
    }

    // Elliptical ring wall (Colosseum, Cothon harbor, fortified circular citadels)
    void addEllipticalRing(float cx, float y0, float cz,
                           float innerRx, float innerRz,
                           float outerRx, float outerRz,
                           float height, int segments, ColorE col,
                           int skipStart = -1, int skipEnd = -1) {
        const float y1 = y0 + height;
        for (int i = 0; i < segments; ++i) {
            if (skipStart >= 0 && i >= skipStart && i <= skipEnd) continue;
            const float a0 = kTwoPi * static_cast<float>(i) / static_cast<float>(segments);
            const float a1 = kTwoPi * static_cast<float>(i + 1) / static_cast<float>(segments);
            const float c0 = std::cos(a0), s0 = std::sin(a0);
            const float c1 = std::cos(a1), s1 = std::sin(a1);

            const V3 ob0{cx + outerRx * c0, y0, cz + outerRz * s0};
            const V3 ob1{cx + outerRx * c1, y0, cz + outerRz * s1};
            const V3 ot0{cx + outerRx * c0, y1, cz + outerRz * s0};
            const V3 ot1{cx + outerRx * c1, y1, cz + outerRz * s1};

            const V3 ib0{cx + innerRx * c0, y0, cz + innerRz * s0};
            const V3 ib1{cx + innerRx * c1, y0, cz + innerRz * s1};
            const V3 it0{cx + innerRx * c0, y1, cz + innerRz * s0};
            const V3 it1{cx + innerRx * c1, y1, cz + innerRz * s1};

            // Outer wall
            pushQuad(ob1, ob0, ot0, ot1, col);
            // Inner wall
            pushQuad(ib0, ib1, it1, it0, shadeColor(col, 0.88f));
            // Top rim
            pushQuad(ot0, it0, it1, ot1, shadeColor(col, 1.04f));
        }
    }

    // Grounded foundation skirt so miniatures never float on hilly terrain
    void addPlinth(float rx, float rz, ColorE col, float topY = 0.14f, float skirtDepth = 0.45f) {
        addTaperedBox(0.0f, -skirtDepth, 0.0f,
                      rx * 2.15f, rz * 2.15f,
                      rx * 1.92f, rz * 1.92f,
                      skirtDepth + topY, col);
    }

    // Perimeter fortification wall with 4 corner towers
    void addWalledEnclosure(float halfX, float halfZ, float y0,
                            float wallH, float wallThick,
                            ColorE wallCol, ColorE towerCol, float towerH) {
        const float spanX = halfX * 2.0f;
        const float spanZ = halfZ * 2.0f;
        addBox(0.0f, y0, -halfZ, spanX, wallH, wallThick, wallCol);
        addBox(0.0f, y0, +halfZ, spanX, wallH, wallThick, wallCol);
        addBox(-halfX, y0, 0.0f, wallThick, wallH, spanZ, wallCol);
        addBox(+halfX, y0, 0.0f, wallThick, wallH, spanZ, wallCol);

        const float tw = wallThick * 1.85f;
        addBox(-halfX, y0, -halfZ, tw, towerH, tw, towerCol);
        addBox(+halfX, y0, -halfZ, tw, towerH, tw, towerCol);
        addBox(-halfX, y0, +halfZ, tw, towerH, tw, towerCol);
        addBox(+halfX, y0, +halfZ, tw, towerH, tw, towerCol);
    }
};

// ============================================================================
// Cultural Architectural Color Palettes
// ============================================================================
struct CulturePalette {
    ColorE plinth;
    ColorE wall;
    ColorE wallAlt;
    ColorE roof;
    ColorE accent;
    ColorE gold;
};

[[nodiscard]] CulturePalette paletteForCulture(CultureStyle style) noexcept {
    switch (style) {
        case CultureStyle::MesopotamianMudbrick:
            return {
                {174, 146, 108, 0}, {214, 178, 128, 0}, {192, 152, 102, 0},
                {168, 126, 84, 0},  {52, 94, 148, 0},   {224, 184, 78, 60}
            };
        case CultureStyle::EgyptianMonumental:
            return {
                {194, 166, 118, 0}, {232, 206, 154, 0}, {212, 182, 126, 0},
                {188, 156, 104, 0}, {46, 122, 134, 0},  {238, 198, 76, 80}
            };
        case CultureStyle::GrecoRomanClassical:
            return {
                {176, 166, 148, 0}, {238, 232, 218, 0}, {218, 208, 190, 0},
                {186, 84, 58, 0},   {148, 52, 46, 0},   {232, 192, 82, 50}
            };
        case CultureStyle::IslamicDome:
            return {
                {184, 166, 132, 0}, {236, 224, 198, 0}, {216, 198, 166, 0},
                {48, 134, 148, 0},  {196, 142, 62, 0},  {236, 196, 82, 65}
            };
        case CultureStyle::EastAsianPagoda:
            return {
                {148, 142, 132, 0}, {228, 220, 204, 0}, {178, 56, 46, 0},
                {64, 76, 88, 0},    {184, 54, 44, 0},   {232, 190, 74, 55}
            };
        case CultureStyle::SouthAsianTemple:
            return {
                {166, 134, 104, 0}, {214, 158, 112, 0}, {192, 132, 88, 0},
                {174, 96, 62, 0},   {222, 178, 86, 0},  {238, 196, 78, 60}
            };
        case CultureStyle::MesoamericanPyramid:
            return {
                {128, 136, 112, 0}, {194, 188, 170, 0}, {168, 162, 144, 0},
                {156, 74, 56, 0},   {58, 124, 92, 0},   {226, 184, 72, 45}
            };
        case CultureStyle::CelticNordicTimber:
            return {
                {134, 128, 112, 0}, {154, 118, 84, 0},  {132, 98, 68, 0},
                {96, 84, 66, 0},    {72, 104, 82, 0},   {214, 176, 86, 35}
            };
        case CultureStyle::MedievalEuropeanStone:
            return {
                {142, 138, 128, 0}, {188, 184, 174, 0}, {162, 158, 148, 0},
                {146, 68, 56, 0},   {68, 86, 112, 0},   {224, 186, 84, 40}
            };
        case CultureStyle::PrehistoricMegalith:
            return {
                {136, 132, 114, 0}, {158, 152, 140, 0}, {132, 126, 116, 0},
                {152, 124, 82, 0},  {112, 106, 94, 0},  {236, 148, 52, 120}
            };
        case CultureStyle::EarlyModernColonial:
        case CultureStyle::IndustrialModern:
            return {
                {146, 142, 136, 0}, {218, 206, 190, 0}, {176, 102, 82, 0},
                {82, 90, 104, 0},   {62, 108, 124, 0},  {228, 194, 96, 50}
            };
        default:
            return {
                {168, 154, 132, 0}, {224, 212, 192, 0}, {198, 184, 162, 0},
                {168, 86, 62, 0},   {122, 94, 72, 0},   {228, 188, 78, 50}
            };
    }
}

// ============================================================================
// Bespoke Low-Poly 3D Hero Wonders
// ============================================================================
void buildWonderMesh(MeshBuilder& mb, WonderId wonder, bool simplified) {
    switch (wonder) {
        case WonderId::GreatPyramids: {
            mb.aoHeightRef = 4.2f;
            const ColorE sand{206, 178, 124, 0};
            const ColorE lime{234, 204, 142, 0};
            const ColorE limeWarm{222, 190, 128, 0};
            const ColorE cap{248, 232, 184, 25};
            mb.addPlinth(3.3f, 2.7f, sand, 0.14f);
            // Great Pyramid of Khufu (center-back)
            mb.addPyramid(0.35f, 0.14f, -0.45f, 3.0f, 3.0f, 2.65f, lime);
            mb.addPyramid(0.35f, 2.34f, -0.45f, 0.52f, 0.52f, 0.46f, cap);
            // Pyramid of Khafre (front-left)
            mb.addPyramid(-1.45f, 0.14f, 0.65f, 2.25f, 2.25f, 2.05f, limeWarm);
            mb.addPyramid(-1.45f, 1.84f, 0.65f, 0.40f, 0.40f, 0.36f, cap);
            // Pyramid of Menkaure (front-right)
            mb.addPyramid(1.75f, 0.14f, 1.05f, 1.35f, 1.35f, 1.18f, lime);
            if (!simplified) {
                // Miniature Sphinx silhouette on the approach
                mb.addBox(0.35f, 0.14f, 1.48f, 0.85f, 0.32f, 0.36f, limeWarm);
                mb.addTaperedBox(0.72f, 0.42f, 1.48f, 0.32f, 0.30f, 0.22f, 0.22f, 0.34f, lime);
            }
            break;
        }

        case WonderId::ZigguratOfUr: {
            mb.aoHeightRef = 3.8f;
            const ColorE adobe1{214, 174, 120, 0};
            const ColorE adobe2{202, 160, 108, 0};
            const ColorE adobe3{188, 146, 96, 0};
            const ColorE shrine{74, 124, 174, 20};
            mb.addPlinth(3.0f, 2.6f, {178, 148, 106, 0}, 0.14f);
            // 3 monumental battered terraces
            mb.addTaperedBox(0.0f, 0.14f, 0.0f, 4.4f, 3.6f, 3.85f, 3.15f, 0.92f, adobe1);
            mb.addTaperedBox(0.0f, 1.06f, 0.0f, 3.15f, 2.55f, 2.75f, 2.20f, 0.78f, adobe2);
            mb.addTaperedBox(0.0f, 1.84f, 0.0f, 2.05f, 1.65f, 1.78f, 1.42f, 0.65f, adobe3);
            // Glazed blue-brick summit temple of Nanna
            mb.addBox(0.0f, 2.49f, 0.0f, 1.12f, 0.62f, 0.88f, shrine);
            // Central grand staircase ramp
            mb.addTaperedBox(0.0f, 0.14f, 1.75f, 0.72f, 1.35f, 0.56f, 0.55f, 1.15f, {226, 192, 138, 0});
            if (!simplified) {
                mb.addBox(-1.15f, 0.14f, 1.55f, 0.85f, 0.55f, 0.34f, adobe2);
                mb.addBox(+1.15f, 0.14f, 1.55f, 0.85f, 0.55f, 0.34f, adobe2);
            }
            break;
        }

        case WonderId::Parthenon: {
            mb.aoHeightRef = 3.5f;
            const ColorE rock{172, 164, 148, 0};
            const ColorE marble{242, 236, 222, 0};
            const ColorE marbleWarm{224, 214, 194, 0};
            const ColorE roof{192, 92, 62, 0};
            mb.addPlinth(3.0f, 2.2f, rock, 0.36f);
            // 3-step stylobate
            mb.addBox(0.0f, 0.36f, 0.0f, 4.35f, 0.22f, 2.55f, marbleWarm);
            mb.addBox(0.0f, 0.58f, 0.0f, 4.05f, 0.18f, 2.30f, marble);
            // Inner cella sanctuary
            mb.addBox(0.0f, 0.76f, 0.0f, 2.75f, 1.25f, 1.25f, marbleWarm);
            // Doric peristyle columns
            const int colsX = simplified ? 5 : 7;
            for (int i = 0; i < colsX; ++i) {
                const float x = -1.80f + 3.60f * static_cast<float>(i) / static_cast<float>(colsX - 1);
                mb.addPrism(x, 0.76f, -0.96f, 0.11f, 0.09f, 1.32f, 6, marble, 0.0f, false);
                mb.addPrism(x, 0.76f, +0.96f, 0.11f, 0.09f, 1.32f, 6, marble, 0.0f, false);
            }
            mb.addPrism(-1.80f, 0.76f, 0.0f, 0.11f, 0.09f, 1.32f, 6, marble, 0.0f, false);
            mb.addPrism(+1.80f, 0.76f, 0.0f, 0.11f, 0.09f, 1.32f, 6, marble, 0.0f, false);
            // Entablature + gabled pediment roof
            mb.addGabledHouse(0.0f, 2.06f, 0.0f, 4.05f, 0.28f, 2.28f, 0.68f, marble, roof);
            break;
        }

        case WonderId::Colosseum: {
            mb.aoHeightRef = 3.6f;
            const ColorE travertine{228, 212, 182, 0};
            const ColorE travUpper{238, 226, 198, 0};
            const ColorE sand{214, 184, 134, 0};
            mb.addPlinth(3.1f, 2.6f, {168, 158, 142, 0}, 0.14f);
            // Arena floor
            mb.addPrism(0.0f, 0.14f, 0.0f, 1.85f, 1.85f, 0.12f, 12, sand);
            // Elliptical 3-tier facade
            const int segs = simplified ? 12 : 16;
            mb.addEllipticalRing(0.0f, 0.14f, 0.0f, 1.55f, 1.22f, 2.55f, 2.05f, 0.75f, segs, travertine);
            mb.addEllipticalRing(0.0f, 0.89f, 0.0f, 1.65f, 1.30f, 2.48f, 1.98f, 0.72f, segs, travUpper);
            // Iconic partial upper attic wall (higher on one side like the historical silhouette)
            mb.addEllipticalRing(0.0f, 1.61f, 0.0f, 1.80f, 1.42f, 2.42f, 1.92f, 0.58f, segs, travertine, segs / 2, segs - 1);
            break;
        }

        case WonderId::LighthouseAlex: {
            mb.aoHeightRef = 5.2f;
            const ColorE seaRock{166, 158, 144, 0};
            const ColorE stone{236, 224, 198, 0};
            const ColorE trim{214, 196, 162, 0};
            const ColorE beacon{255, 206, 86, 220};
            mb.addPlinth(2.5f, 2.5f, seaRock, 0.24f);
            // Fortress courtyard base
            mb.addBox(0.0f, 0.24f, 0.0f, 3.2f, 0.55f, 3.2f, trim);
            // Stage 1: Tapering square tower
            mb.addTaperedBox(0.0f, 0.79f, 0.0f, 1.85f, 1.85f, 1.42f, 1.42f, 2.05f, stone);
            // Stage 2: Octagonal mid-tier
            mb.addPrism(0.0f, 2.84f, 0.0f, 0.86f, 0.72f, 1.15f, 8, trim);
            // Stage 3: Cylindrical lantern + glowing fire beacon + dome cap
            mb.addPrism(0.0f, 3.99f, 0.0f, 0.52f, 0.52f, 0.62f, 8, beacon);
            mb.addDome(0.0f, 4.61f, 0.0f, 0.56f, 0.42f, 8, 3, {196, 152, 74, 40});
            break;
        }

        case WonderId::HagiaSophia: {
            mb.aoHeightRef = 4.2f;
            const ColorE stucco{232, 194, 162, 0};
            const ColorE terracotta{186, 94, 72, 0};
            const ColorE leadDome{124, 134, 144, 0};
            const ColorE gold{240, 202, 86, 70};
            mb.addPlinth(3.1f, 2.8f, {168, 156, 140, 0}, 0.16f);
            // Main basilica nave
            mb.addBox(0.0f, 0.16f, 0.0f, 4.0f, 1.45f, 3.3f, stucco);
            mb.addBox(0.0f, 1.61f, 0.0f, 2.7f, 0.62f, 2.5f, terracotta);
            // Grand central dome + two flanking semi-domes
            mb.addDome(0.0f, 2.20f, 0.0f, 1.25f, 1.12f, simplified ? 8 : 12, 3, leadDome);
            mb.addDome(-1.35f, 1.55f, 0.0f, 0.82f, 0.68f, 8, 2, leadDome);
            mb.addDome(+1.35f, 1.55f, 0.0f, 0.82f, 0.68f, 8, 2, leadDome);
            mb.addPrism(0.0f, 3.30f, 0.0f, 0.08f, 0.02f, 0.42f, 5, gold);
            // Four slender corner towers
            const float cx[4] = {-2.15f, +2.15f, -2.15f, +2.15f};
            const float cz[4] = {-1.75f, -1.75f, +1.75f, +1.75f};
            for (int i = 0; i < 4; ++i) {
                mb.addPrism(cx[i], 0.16f, cz[i], 0.22f, 0.16f, 2.85f, 6, stucco);
                mb.addPrism(cx[i], 3.01f, cz[i], 0.18f, 0.0f, 0.55f, 6, leadDome);
            }
            break;
        }

        case WonderId::FirstTemple: {
            mb.aoHeightRef = 3.8f;
            const ColorE stone{232, 218, 188, 0};
            const ColorE cedar{174, 118, 72, 0};
            const ColorE gold{242, 202, 82, 95};
            mb.addPlinth(3.0f, 2.4f, {178, 166, 144, 0}, 0.28f);
            // Inner courtyard perimeter wall
            mb.addWalledEnclosure(2.35f, 1.75f, 0.28f, 0.62f, 0.26f, stone, stone, 0.88f);
            // Sanctuary hall (Hekhal) + elevated gilded facade
            mb.addBox(-0.45f, 0.28f, 0.0f, 2.35f, 1.55f, 1.42f, stone);
            mb.addBox(-0.45f, 1.83f, 0.0f, 2.42f, 0.22f, 1.48f, cedar);
            mb.addBox(+0.78f, 0.28f, 0.0f, 0.45f, 1.88f, 1.56f, gold);
            // Twin bronze pillars (Jachin & Boaz) + bronze altar
            mb.addPrism(1.18f, 0.28f, -0.45f, 0.13f, 0.12f, 1.55f, 6, gold);
            mb.addPrism(1.18f, 0.28f, +0.45f, 0.13f, 0.12f, 1.55f, 6, gold);
            mb.addBox(1.68f, 0.28f, 0.0f, 0.55f, 0.42f, 0.55f, {184, 118, 56, 30});
            break;
        }

        case WonderId::SecondTemple: {
            mb.aoHeightRef = 4.2f;
            const ColorE marble{244, 238, 226, 0};
            const ColorE warmStone{222, 208, 182, 0};
            const ColorE roof{182, 84, 58, 0};
            const ColorE gold{246, 208, 86, 105};
            // Expansive Herodian Temple Mount platform
            mb.addPlinth(3.5f, 2.8f, warmStone, 0.42f);
            mb.addWalledEnclosure(2.95f, 2.25f, 0.42f, 0.58f, 0.28f, warmStone, marble, 0.88f);
            // Royal Stoa along south edge
            mb.addGabledHouse(0.0f, 0.42f, 1.75f, 4.6f, 0.52f, 0.72f, 0.28f, marble, roof);
            // Inner sanctuary court + towering white & gold Holy of Holies pylon
            mb.addBox(-0.35f, 0.42f, -0.25f, 2.45f, 1.55f, 1.55f, marble);
            mb.addBox(+0.72f, 0.42f, -0.25f, 0.65f, 2.45f, 2.05f, marble);
            mb.addBox(+0.86f, 0.52f, -0.25f, 0.42f, 2.25f, 1.15f, gold);
            break;
        }

        case WonderId::IshtarGate: {
            mb.aoHeightRef = 3.8f;
            const ColorE lapis{42, 92, 168, 20};
            const ColorE lapisDeep{32, 72, 138, 15};
            const ColorE goldBand{234, 192, 74, 70};
            const ColorE mudbrick{206, 168, 118, 0};
            mb.addPlinth(3.1f, 2.2f, {178, 148, 108, 0}, 0.14f);
            // Flanking Babylonian mudbrick processional walls
            mb.addBox(-2.05f, 0.14f, 0.0f, 1.35f, 1.35f, 1.15f, mudbrick);
            mb.addBox(+2.05f, 0.14f, 0.0f, 1.35f, 1.35f, 1.15f, mudbrick);
            // Twin glazed lapis-blue towers
            mb.addBox(-0.98f, 0.14f, 0.0f, 1.12f, 2.45f, 1.38f, lapis);
            mb.addBox(+0.98f, 0.14f, 0.0f, 1.12f, 2.45f, 1.38f, lapis);
            // Central bridge arch lintel
            mb.addBox(0.0f, 1.38f, 0.0f, 1.05f, 0.85f, 1.22f, lapisDeep);
            // Gold relief frieze bands + crenellation caps
            mb.addBox(-0.98f, 2.59f, 0.0f, 1.18f, 0.22f, 1.44f, goldBand);
            mb.addBox(+0.98f, 2.59f, 0.0f, 1.18f, 0.22f, 1.44f, goldBand);
            mb.addBox(0.0f, 2.23f, 0.0f, 1.08f, 0.18f, 1.26f, goldBand);
            break;
        }

        case WonderId::CothonCarthage: {
            mb.aoHeightRef = 3.0f;
            const ColorE stone{226, 206, 174, 0};
            const ColorE roof{186, 86, 60, 0};
            const ColorE water{36, 118, 138, 0};
            mb.addPlinth(3.1f, 3.1f, {174, 162, 138, 0}, 0.12f);
            // Circular inner harbor basin
            mb.addPrism(0.0f, 0.12f, 0.0f, 2.05f, 2.05f, 0.08f, 12, water);
            // Fortified circular Punic boathouse ring with entrance channel
            const int segs = simplified ? 10 : 14;
            mb.addEllipticalRing(0.0f, 0.14f, 0.0f, 1.75f, 1.75f, 2.55f, 2.55f, 0.72f, segs, stone, 0, 1);
            mb.addEllipticalRing(0.0f, 0.86f, 0.0f, 1.80f, 1.80f, 2.48f, 2.48f, 0.24f, segs, roof, 0, 1);
            // Central Admiralty Island + naval pavilion
            mb.addPrism(0.0f, 0.14f, 0.0f, 0.92f, 0.86f, 0.35f, 8, stone);
            mb.addGabledHouse(0.0f, 0.49f, 0.0f, 0.95f, 0.62f, 0.72f, 0.36f, stone, roof);
            break;
        }

        case WonderId::TempleOfArtemis: {
            mb.aoHeightRef = 3.8f;
            const ColorE marble{244, 238, 224, 0};
            const ColorE warm{222, 210, 188, 0};
            const ColorE roof{184, 96, 66, 0};
            mb.addPlinth(3.2f, 2.4f, {172, 162, 146, 0}, 0.22f);
            mb.addBox(0.0f, 0.22f, 0.0f, 4.6f, 0.28f, 2.8f, warm);
            mb.addBox(0.0f, 0.50f, 0.0f, 2.8f, 1.42f, 1.35f, warm);
            const int cols = simplified ? 5 : 7;
            for (int i = 0; i < cols; ++i) {
                const float x = -1.95f + 3.90f * static_cast<float>(i) / static_cast<float>(cols - 1);
                mb.addPrism(x, 0.50f, -1.12f, 0.10f, 0.09f, 1.52f, 6, marble, 0.0f, false);
                mb.addPrism(x, 0.50f, +1.12f, 0.10f, 0.09f, 1.52f, 6, marble, 0.0f, false);
            }
            mb.addGabledHouse(0.0f, 2.00f, 0.0f, 4.4f, 0.30f, 2.55f, 0.76f, marble, roof);
            break;
        }

        case WonderId::MountSinai: {
            mb.aoHeightRef = 4.6f;
            const ColorE granite{164, 96, 74, 0};
            const ColorE graniteLight{188, 118, 88, 0};
            const ColorE scree{196, 158, 114, 0};
            const ColorE summitGlow{255, 222, 128, 185};
            mb.addPlinth(3.2f, 2.8f, scree, 0.18f);
            // Multi-faceted desert granite peak cluster
            mb.addPyramid(0.0f, 0.18f, 0.0f, 3.6f, 3.2f, 3.65f, granite, 0.25f);
            mb.addPyramid(-1.25f, 0.18f, 0.55f, 2.1f, 2.0f, 2.15f, graniteLight, -0.35f);
            mb.addPyramid(+1.30f, 0.18f, -0.45f, 1.95f, 1.85f, 1.95f, graniteLight, 0.60f);
            // Radiant beacon crown at the summit
            mb.addPrism(0.0f, 3.65f, 0.0f, 0.28f, 0.0f, 0.55f, 6, summitGlow);
            break;
        }

        case WonderId::Petra: {
            mb.aoHeightRef = 3.8f;
            const ColorE roseCliff{182, 102, 82, 0};
            const ColorE roseCarved{214, 134, 108, 0};
            const ColorE roseBright{232, 158, 128, 0};
            mb.addPlinth(3.0f, 2.2f, {168, 108, 84, 0}, 0.14f);
            // Towering sandstone canyon cliff backdrop
            mb.addTaperedBox(0.0f, 0.14f, -0.45f, 4.6f, 1.75f, 3.9f, 1.25f, 3.15f, roseCliff);
            // Carved Al-Khazneh Treasury facade
            mb.addBox(0.0f, 0.14f, 0.55f, 2.55f, 1.25f, 0.45f, roseCarved);
            for (int i = 0; i < 4; ++i) {
                const float x = -0.95f + 0.63f * static_cast<float>(i);
                mb.addPrism(x, 0.14f, 0.82f, 0.10f, 0.09f, 1.25f, 6, roseBright);
            }
            mb.addGabledHouse(0.0f, 1.38f, 0.62f, 2.55f, 0.22f, 0.52f, 0.42f, roseBright, roseCarved);
            // Upper tholos urn
            mb.addPrism(0.0f, 1.88f, 0.62f, 0.42f, 0.36f, 0.72f, 8, roseBright);
            mb.addPrism(0.0f, 2.60f, 0.62f, 0.44f, 0.0f, 0.42f, 8, roseCarved);
            break;
        }

        case WonderId::GreatWall: {
            mb.aoHeightRef = 3.4f;
            const ColorE stone{198, 192, 178, 0};
            const ColorE trim{164, 158, 146, 0};
            const ColorE roof{76, 86, 98, 0};
            mb.addPlinth(3.4f, 1.6f, {146, 144, 128, 0}, 0.22f);
            // Stepped mountain wall rampart
            mb.addBox(-1.4f, 0.22f, -0.25f, 2.4f, 1.05f, 0.78f, stone, 0.18f);
            mb.addBox(+1.4f, 0.22f, +0.25f, 2.4f, 1.28f, 0.78f, stone, -0.16f);
            // Twin beacon watchtowers
            mb.addTaperedBox(-1.95f, 0.22f, -0.35f, 1.18f, 1.18f, 1.02f, 1.02f, 1.85f, trim);
            mb.addGabledHouse(-1.95f, 2.07f, -0.35f, 1.10f, 0.18f, 1.02f, 0.38f, stone, roof);
            mb.addTaperedBox(+1.85f, 0.22f, +0.35f, 1.24f, 1.24f, 1.06f, 1.06f, 2.15f, trim);
            mb.addGabledHouse(+1.85f, 2.37f, +0.35f, 1.16f, 0.18f, 1.06f, 0.42f, stone, roof);
            break;
        }

        case WonderId::Stonehenge: {
            mb.aoHeightRef = 2.6f;
            const ColorE turf{138, 152, 108, 0};
            const ColorE sarsen{158, 154, 146, 0};
            const ColorE lintel{174, 170, 160, 0};
            mb.addPlinth(2.8f, 2.8f, turf, 0.18f);
            const int pairs = simplified ? 6 : 8;
            for (int i = 0; i < pairs; ++i) {
                const float ang = kTwoPi * static_cast<float>(i) / static_cast<float>(pairs);
                const float r = 1.65f;
                const float cx = std::cos(ang) * r;
                const float cz = std::sin(ang) * r;
                mb.addBox(cx, 0.18f, cz, 0.34f, 1.35f, 0.24f, sarsen, -ang);
                if (i % 2 == 0) {
                    const float angMid = ang + kPi / static_cast<float>(pairs);
                    mb.addBox(std::cos(angMid) * r, 1.50f, std::sin(angMid) * r,
                              0.28f, 0.26f, 1.25f, lintel, -angMid);
                }
            }
            // Inner taller trilithon
            mb.addBox(-0.48f, 0.18f, -0.25f, 0.36f, 1.85f, 0.28f, sarsen);
            mb.addBox(+0.48f, 0.18f, -0.25f, 0.36f, 1.85f, 0.28f, sarsen);
            mb.addBox(0.0f, 2.02f, -0.25f, 1.45f, 0.30f, 0.34f, lintel);
            break;
        }

        case WonderId::AngkorWat: {
            mb.aoHeightRef = 4.4f;
            const ColorE stone{188, 172, 146, 0};
            const ColorE darkStone{154, 138, 116, 0};
            mb.addPlinth(3.2f, 3.2f, {136, 148, 114, 0}, 0.16f);
            mb.addBox(0.0f, 0.16f, 0.0f, 4.4f, 0.55f, 4.4f, darkStone);
            mb.addBox(0.0f, 0.71f, 0.0f, 3.2f, 0.55f, 3.2f, stone);
            // Central lotus prang tower
            mb.addTaperedBox(0.0f, 1.26f, 0.0f, 1.15f, 1.15f, 0.65f, 0.65f, 1.35f, stone);
            mb.addPyramid(0.0f, 2.61f, 0.0f, 0.68f, 0.68f, 1.15f, darkStone);
            // 4 corner lotus towers
            const float o = 1.25f;
            const float xs[4] = {-o, +o, -o, +o};
            const float zs[4] = {-o, -o, +o, +o};
            for (int i = 0; i < 4; ++i) {
                mb.addTaperedBox(xs[i], 1.26f, zs[i], 0.75f, 0.75f, 0.42f, 0.42f, 0.95f, stone);
                mb.addPyramid(xs[i], 2.21f, zs[i], 0.45f, 0.45f, 0.72f, darkStone);
            }
            break;
        }

        case WonderId::MachuPicchu: {
            mb.aoHeightRef = 3.8f;
            const ColorE terrace{112, 148, 86, 0};
            const ColorE granite{188, 184, 174, 0};
            const ColorE thatch{176, 142, 92, 0};
            mb.addPlinth(3.2f, 2.6f, terrace, 0.25f);
            // Stepped Andean terraces
            mb.addTaperedBox(0.0f, 0.25f, 0.0f, 4.4f, 3.2f, 3.7f, 2.6f, 0.65f, terrace);
            mb.addTaperedBox(-0.25f, 0.90f, -0.15f, 3.1f, 2.2f, 2.6f, 1.8f, 0.60f, terrace);
            // Granite citadel gable houses + Huayna Picchu peak behind
            mb.addGabledHouse(-0.65f, 1.50f, 0.15f, 1.15f, 0.55f, 0.72f, 0.38f, granite, thatch);
            mb.addGabledHouse(+0.55f, 1.50f, -0.10f, 0.95f, 0.52f, 0.68f, 0.35f, granite, thatch, 0.25f);
            mb.addPyramid(1.35f, 0.25f, -0.95f, 1.85f, 1.65f, 2.95f, {126, 134, 118, 0}, 0.35f);
            break;
        }

        default:
            break;
    }
}

// ============================================================================
// Combinatorial CultureStyle x SettlementTier 3D Miniatures
// ============================================================================
void addCultureHouse(MeshBuilder& mb, CultureStyle culture, const CulturePalette& pal,
                     float x, float y, float z, float sx, float sy, float sz, float yaw) {
    switch (culture) {
        case CultureStyle::MesopotamianMudbrick:
        case CultureStyle::EgyptianMonumental:
        case CultureStyle::MesoamericanPyramid:
            // Flat-roofed courtyard / mudbrick / sandstone block
            mb.addBox(x, y, z, sx, sy, sz, pal.wall, yaw);
            mb.addBox(x, y + sy, z, sx * 0.88f, sy * 0.14f, sz * 0.88f, pal.wallAlt, yaw);
            break;
        case CultureStyle::IslamicDome:
            mb.addBox(x, y, z, sx, sy, sz, pal.wall, yaw);
            mb.addDome(x, y + sy, z, std::min(sx, sz) * 0.38f, sy * 0.52f, 7, 2, pal.roof);
            break;
        case CultureStyle::EastAsianPagoda:
            mb.addBox(x, y, z, sx * 0.86f, sy, sz * 0.86f, pal.wall, yaw);
            mb.addTaperedBox(x, y + sy, z, sx * 1.18f, sz * 1.18f, sx * 0.55f, sz * 0.55f, sy * 0.45f, pal.roof, yaw);
            break;
        case CultureStyle::PrehistoricMegalith:
            mb.addPrism(x, y, z, sx * 0.48f, sx * 0.46f, sy * 0.72f, 7, pal.wall, yaw);
            mb.addPrism(x, y + sy * 0.72f, z, sx * 0.56f, 0.0f, sy * 0.65f, 7, pal.roof, yaw);
            break;
        default:
            // Greco-Roman, Medieval, Celtic, Colonial pitched-roof house
            mb.addGabledHouse(x, y, z, sx, sy, sz, sy * 0.52f, pal.wall, pal.roof, yaw);
            break;
    }
}

void addCultureCenterpiece(MeshBuilder& mb, CultureStyle culture, const CulturePalette& pal,
                           float y, float scaleMul, bool simplified) {
    switch (culture) {
        case CultureStyle::MesopotamianMudbrick:
            mb.addTaperedBox(0.0f, y, 0.0f, 1.95f * scaleMul, 1.75f * scaleMul,
                             1.55f * scaleMul, 1.38f * scaleMul, 0.75f * scaleMul, pal.wall);
            mb.addTaperedBox(0.0f, y + 0.75f * scaleMul, 0.0f, 1.25f * scaleMul, 1.12f * scaleMul,
                             0.98f * scaleMul, 0.88f * scaleMul, 0.62f * scaleMul, pal.wallAlt);
            mb.addBox(0.0f, y + 1.37f * scaleMul, 0.0f, 0.68f * scaleMul, 0.45f * scaleMul, 0.58f * scaleMul, pal.accent);
            break;

        case CultureStyle::EgyptianMonumental:
            // Twin battered temple pylons + slender obelisk
            mb.addTaperedBox(-0.55f * scaleMul, y, 0.0f, 0.78f * scaleMul, 0.58f * scaleMul,
                             0.62f * scaleMul, 0.44f * scaleMul, 1.45f * scaleMul, pal.wall);
            mb.addTaperedBox(+0.55f * scaleMul, y, 0.0f, 0.78f * scaleMul, 0.58f * scaleMul,
                             0.62f * scaleMul, 0.44f * scaleMul, 1.45f * scaleMul, pal.wall);
            mb.addBox(0.0f, y, -0.58f * scaleMul, 1.35f * scaleMul, 0.95f * scaleMul, 0.95f * scaleMul, pal.wallAlt);
            mb.addTaperedBox(0.0f, y, +0.62f * scaleMul, 0.24f * scaleMul, 0.24f * scaleMul,
                             0.14f * scaleMul, 0.14f * scaleMul, 1.75f * scaleMul, pal.wall);
            mb.addPyramid(0.0f, y + 1.75f * scaleMul, +0.62f * scaleMul,
                          0.16f * scaleMul, 0.16f * scaleMul, 0.24f * scaleMul, pal.gold);
            break;

        case CultureStyle::GrecoRomanClassical:
            // Pedimented temple on stepped podium
            mb.addBox(0.0f, y, 0.0f, 1.95f * scaleMul, 0.24f * scaleMul, 1.35f * scaleMul, pal.wallAlt);
            mb.addGabledHouse(0.0f, y + 0.24f * scaleMul, 0.0f,
                              1.72f * scaleMul, 0.98f * scaleMul, 1.12f * scaleMul, 0.48f * scaleMul,
                              pal.wall, pal.roof);
            if (!simplified) {
                for (int i = -1; i <= 1; ++i) {
                    mb.addPrism(static_cast<float>(i) * 0.52f * scaleMul, y + 0.24f * scaleMul,
                                0.60f * scaleMul, 0.08f * scaleMul, 0.07f * scaleMul,
                                0.96f * scaleMul, 5, pal.wall, 0.0f, false);
                }
            }
            break;

        case CultureStyle::IslamicDome:
            mb.addBox(0.0f, y, 0.0f, 1.65f * scaleMul, 1.05f * scaleMul, 1.65f * scaleMul, pal.wall);
            mb.addDome(0.0f, y + 1.05f * scaleMul, 0.0f, 0.78f * scaleMul, 0.78f * scaleMul, 8, 3, pal.roof);
            mb.addPrism(1.02f * scaleMul, y, -0.78f * scaleMul, 0.18f * scaleMul, 0.13f * scaleMul,
                        2.15f * scaleMul, 6, pal.wallAlt);
            mb.addPrism(1.02f * scaleMul, y + 2.15f * scaleMul, -0.78f * scaleMul, 0.16f * scaleMul, 0.0f,
                        0.38f * scaleMul, 6, pal.gold);
            break;

        case CultureStyle::EastAsianPagoda:
            for (int tier = 0; tier < 3; ++tier) {
                const float f = 1.0f - 0.22f * static_cast<float>(tier);
                const float ty = y + static_cast<float>(tier) * 0.68f * scaleMul;
                mb.addBox(0.0f, ty, 0.0f, 1.25f * f * scaleMul, 0.48f * scaleMul, 1.25f * f * scaleMul, pal.wall);
                mb.addTaperedBox(0.0f, ty + 0.48f * scaleMul, 0.0f,
                                 1.65f * f * scaleMul, 1.65f * f * scaleMul,
                                 0.95f * f * scaleMul, 0.95f * f * scaleMul,
                                 0.22f * scaleMul, pal.roof);
            }
            mb.addPrism(0.0f, y + 2.08f * scaleMul, 0.0f, 0.08f * scaleMul, 0.0f, 0.45f * scaleMul, 5, pal.gold);
            break;

        case CultureStyle::MesoamericanPyramid:
        case CultureStyle::SouthAsianTemple:
            mb.addTaperedBox(0.0f, y, 0.0f, 2.0f * scaleMul, 2.0f * scaleMul,
                             1.45f * scaleMul, 1.45f * scaleMul, 0.75f * scaleMul, pal.wall);
            mb.addTaperedBox(0.0f, y + 0.75f * scaleMul, 0.0f, 1.35f * scaleMul, 1.35f * scaleMul,
                             0.88f * scaleMul, 0.88f * scaleMul, 0.68f * scaleMul, pal.wallAlt);
            mb.addBox(0.0f, y + 1.43f * scaleMul, 0.0f, 0.72f * scaleMul, 0.48f * scaleMul, 0.72f * scaleMul, pal.roof);
            break;

        default:
            // Fortified stone/timber keep tower
            mb.addBox(0.0f, y, 0.0f, 1.45f * scaleMul, 1.65f * scaleMul, 1.45f * scaleMul, pal.wall);
            mb.addPyramid(0.0f, y + 1.65f * scaleMul, 0.0f,
                          1.62f * scaleMul, 1.62f * scaleMul, 0.72f * scaleMul, pal.roof);
            break;
    }
}

void buildSettlementMesh(MeshBuilder& mb, const PoiKeyframe& kf, uint32_t seed, bool simplified) {
    const CulturePalette pal = paletteForCulture(kf.culture);
    MiniRng rng(seed ^ (static_cast<uint32_t>(kf.tier) * 2654435761u));

    switch (kf.tier) {
        case SettlementTier::Camp: {
            mb.aoHeightRef = 1.6f;
            mb.addPlinth(1.35f, 1.25f, pal.plinth, 0.08f, 0.30f);
            // 2-3 pitched low-poly tents + glowing campfire
            const ColorE tentCol{226, 206, 168, 0};
            const ColorE tentAlt{198, 166, 124, 0};
            mb.addPyramid(-0.55f, 0.08f, -0.30f, 0.85f, 0.85f, 0.78f, tentCol, rng.nextFloat(-0.4f, 0.4f));
            mb.addPyramid(+0.60f, 0.08f, -0.22f, 0.78f, 0.78f, 0.72f, tentAlt, rng.nextFloat(-0.4f, 0.4f));
            if (!simplified) {
                mb.addPyramid(-0.08f, 0.08f, +0.58f, 0.72f, 0.72f, 0.64f, tentCol, rng.nextFloat(-0.4f, 0.4f));
            }
            // Campfire embers
            mb.addPrism(0.05f, 0.08f, 0.08f, 0.22f, 0.04f, 0.34f, 5, {255, 162, 58, 210});
            break;
        }

        case SettlementTier::Ruins: {
            mb.aoHeightRef = 2.0f;
            const ColorE ruinStone{176, 168, 152, 0};
            const ColorE ruinDark{144, 136, 122, 0};
            mb.addPlinth(1.9f, 1.7f, {152, 146, 130, 0}, 0.10f);
            // Broken perimeter wall stubs
            mb.addBox(-0.85f, 0.10f, -0.75f, 1.15f, 0.62f, 0.28f, ruinStone, 0.12f);
            mb.addBox(+0.80f, 0.10f, +0.65f, 1.05f, 0.48f, 0.28f, ruinDark, -0.18f);
            // Surviving broken columns of varying heights
            mb.addPrism(-0.35f, 0.10f, 0.15f, 0.14f, 0.13f, 1.25f, 6, ruinStone);
            mb.addPrism(+0.38f, 0.10f, -0.22f, 0.14f, 0.13f, 0.88f, 6, ruinStone);
            if (!simplified) {
                mb.addPrism(+0.92f, 0.10f, -0.58f, 0.14f, 0.13f, 0.64f, 6, ruinDark);
                // Fallen rubble block
                mb.addBox(-0.10f, 0.10f, 0.55f, 0.65f, 0.24f, 0.26f, ruinDark, 0.42f);
            }
            break;
        }

        case SettlementTier::Hamlet: {
            mb.aoHeightRef = 2.0f;
            mb.addPlinth(1.75f, 1.55f, pal.plinth, 0.10f);
            const int count = simplified ? 3 : 4;
            const float ox[4] = {-0.68f, +0.65f, -0.15f, +0.58f};
            const float oz[4] = {-0.45f, -0.32f, +0.55f, +0.58f};
            for (int i = 0; i < count; ++i) {
                const float yaw = rng.nextFloat(-0.35f, 0.35f);
                addCultureHouse(mb, kf.culture, pal,
                                ox[i], 0.10f, oz[i],
                                rng.nextFloat(0.68f, 0.92f),
                                rng.nextFloat(0.48f, 0.68f),
                                rng.nextFloat(0.55f, 0.72f),
                                yaw);
            }
            break;
        }

        case SettlementTier::Town: {
            mb.aoHeightRef = 2.6f;
            mb.addPlinth(2.25f, 1.95f, pal.plinth, 0.12f);
            addCultureCenterpiece(mb, kf.culture, pal, 0.12f, 0.78f, simplified);
            const int houses = simplified ? 3 : 5;
            for (int i = 0; i < houses; ++i) {
                const float ang = kTwoPi * static_cast<float>(i) / static_cast<float>(houses) + rng.nextFloat(-0.2f, 0.2f);
                const float r = 1.38f + rng.nextFloat(-0.12f, 0.15f);
                addCultureHouse(mb, kf.culture, pal,
                                std::cos(ang) * r, 0.12f, std::sin(ang) * r * 0.86f,
                                rng.nextFloat(0.68f, 0.88f),
                                rng.nextFloat(0.48f, 0.68f),
                                rng.nextFloat(0.54f, 0.70f),
                                -ang);
            }
            break;
        }

        case SettlementTier::Citadel: {
            mb.aoHeightRef = 3.2f;
            mb.addPlinth(2.55f, 2.25f, pal.plinth, 0.20f);
            mb.addWalledEnclosure(2.05f, 1.75f, 0.20f, 0.68f, 0.24f, pal.wallAlt, pal.wall, 1.08f);
            addCultureCenterpiece(mb, kf.culture, pal, 0.20f, 0.95f, simplified);
            if (!simplified) {
                addCultureHouse(mb, kf.culture, pal, -1.18f, 0.20f, +0.88f, 0.78f, 0.56f, 0.62f, 0.15f);
                addCultureHouse(mb, kf.culture, pal, +1.18f, 0.20f, +0.82f, 0.76f, 0.54f, 0.60f, -0.18f);
            }
            break;
        }

        case SettlementTier::Metropolis: {
            mb.aoHeightRef = 3.8f;
            mb.addPlinth(3.15f, 2.75f, pal.plinth, 0.20f);
            mb.addWalledEnclosure(2.65f, 2.25f, 0.20f, 0.76f, 0.26f, pal.wallAlt, pal.wall, 1.22f);
            addCultureCenterpiece(mb, kf.culture, pal, 0.20f, 1.15f, simplified);
            const int blocks = simplified ? 4 : 6;
            for (int i = 0; i < blocks; ++i) {
                const float ang = kTwoPi * static_cast<float>(i) / static_cast<float>(blocks) + 0.32f;
                const float rx = 1.78f;
                const float rz = 1.48f;
                addCultureHouse(mb, kf.culture, pal,
                                std::cos(ang) * rx, 0.20f, std::sin(ang) * rz,
                                rng.nextFloat(0.76f, 0.98f),
                                rng.nextFloat(0.55f, 0.80f),
                                rng.nextFloat(0.62f, 0.78f),
                                -ang);
            }
            break;
        }

        default:
            break;
    }
}

} // namespace

std::pair<float, float> landmarkBaseFootprint(const PoiKeyframe& kf) noexcept {
    if (kf.wonder != WonderId::None && kf.tier != SettlementTier::Ruins) {
        return {6.8f, 5.8f};
    }
    switch (kf.tier) {
        case SettlementTier::Metropolis: return {6.2f, 5.4f};
        case SettlementTier::Citadel:    return {5.0f, 4.4f};
        case SettlementTier::Town:       return {4.4f, 3.8f};
        case SettlementTier::Hamlet:     return {3.4f, 3.0f};
        case SettlementTier::Ruins:      return {3.8f, 3.4f};
        case SettlementTier::Camp:       return {2.6f, 2.4f};
        default:                         return {3.2f, 3.0f};
    }
}

void emitPoiLandmarkMesh(std::vector<eatscharted::ChartVertex>& outVerts,
                         const PoiKeyframe& kf,
                         float worldX,
                         float baseY,
                         float worldZ,
                         float scale,
                         uint32_t seed,
                         bool simplified) {
    if (kf.tier == SettlementTier::Inactive) return;

    MeshBuilder mb{outVerts, worldX, baseY, worldZ, scale, 3.5f};

    if (kf.wonder != WonderId::None && kf.tier != SettlementTier::Ruins) {
        buildWonderMesh(mb, kf.wonder, simplified);
    } else {
        buildSettlementMesh(mb, kf, seed, simplified);
    }
}

namespace {

[[nodiscard]] uint32_t hashLattice(int gx, int gz, uint32_t seed) noexcept {
    uint32_t h = static_cast<uint32_t>(gx) * 374761393u +
                 static_cast<uint32_t>(gz) * 668265263u +
                 seed * 2147483647u;
    h = (h ^ (h >> 13u)) * 1274126177u;
    return h ^ (h >> 16u);
}

// Low-poly 3D Boreal Spruce / Fir: ~16 triangles
void addLowPolyConifer(MeshBuilder& mb, float ox, float oz, float s, float yaw,
                       ColorE foliage, ColorE topFoliage) {
    const ColorE trunk{108, 78, 52, 0};
    mb.addPrism(ox, -0.18f * s, oz, 0.13f * s, 0.09f * s, 0.72f * s, 5, trunk, yaw, false);
    mb.addPrism(ox, 0.42f * s, oz, 0.62f * s, 0.0f, 1.38f * s, 5, foliage, yaw, false);
    mb.addPrism(ox, 1.20f * s, oz, 0.44f * s, 0.0f, 1.15f * s, 5, topFoliage, yaw + 0.52f, false);
}

// Low-poly 3D Mediterranean Cypress (tall, slender dark emerald flame spire): ~15 triangles
void addLowPolyCypress(MeshBuilder& mb, float ox, float oz, float s, float yaw) {
    const ColorE trunk{104, 78, 54, 0};
    const ColorE darkGreen{42, 86, 54, 0};
    const ColorE tipGreen{56, 102, 64, 0};
    mb.addPrism(ox, -0.18f * s, oz, 0.10f * s, 0.08f * s, 0.52f * s, 5, trunk, yaw, false);
    mb.addPrism(ox, 0.36f * s, oz, 0.24f * s, 0.30f * s, 0.92f * s, 5, darkGreen, yaw, false);
    mb.addPrism(ox, 1.28f * s, oz, 0.30f * s, 0.0f, 1.25f * s, 5, tipGreen, yaw + 0.3f, false);
}

// Low-poly 3D Mediterranean Olive Tree (broad, low silvery-sage crown): ~18 triangles
void addLowPolyOlive(MeshBuilder& mb, float ox, float oz, float s, float yaw) {
    const ColorE trunk{122, 102, 78, 0};
    const ColorE sage{114, 134, 92, 0};
    const ColorE sageSilver{136, 154, 112, 0};
    mb.addPrism(ox, -0.18f * s, oz, 0.15f * s, 0.11f * s, 0.68f * s, 5, trunk, yaw, false);
    mb.addPrism(ox, 0.52f * s, oz, 0.56f * s, 0.82f * s, 0.34f * s, 6, sage, yaw, false);
    mb.addPrism(ox, 0.86f * s, oz, 0.82f * s, 0.38f * s, 0.42f * s, 6, sageSilver, yaw, true);
}

// Low-poly 3D Mediterranean Umbrella Stone Pine (tall bare trunk + wide flat crown): ~18 triangles
void addLowPolyStonePine(MeshBuilder& mb, float ox, float oz, float s, float yaw) {
    const ColorE trunk{128, 86, 58, 0};
    const ColorE crownLow{56, 104, 58, 0};
    const ColorE crownTop{78, 128, 68, 0};
    mb.addPrism(ox, -0.18f * s, oz, 0.13f * s, 0.09f * s, 1.45f * s, 5, trunk, yaw, false);
    mb.addPrism(ox, 1.22f * s, oz, 0.45f * s, 0.96f * s, 0.28f * s, 6, crownLow, yaw, false);
    mb.addPrism(ox, 1.50f * s, oz, 0.96f * s, 0.52f * s, 0.30f * s, 6, crownTop, yaw, true);
}

// Low-poly 3D Cedar of Lebanon (broad horizontal layered boughs): ~22 triangles
void addLowPolyCedar(MeshBuilder& mb, float ox, float oz, float s, float yaw) {
    const ColorE trunk{102, 74, 52, 0};
    const ColorE bough1{46, 88, 60, 0};
    const ColorE bough2{58, 104, 70, 0};
    const ColorE bough3{72, 118, 80, 0};
    mb.addPrism(ox, -0.18f * s, oz, 0.17f * s, 0.11f * s, 1.55f * s, 5, trunk, yaw, false);
    // 3 broad flat horizontal foliage tiers
    mb.addPrism(ox, 0.68f * s, oz, 1.05f * s, 0.72f * s, 0.32f * s, 6, bough1, yaw, true);
    mb.addPrism(ox, 1.22f * s, oz, 0.86f * s, 0.56f * s, 0.30f * s, 6, bough2, yaw + 0.5f, true);
    mb.addPrism(ox, 1.72f * s, oz, 0.62f * s, 0.34f * s, 0.26f * s, 6, bough3, yaw + 1.0f, true);
}

// Low-poly 3D Savanna Umbrella Acacia (slender leaning trunk + flat dry-olive canopy): ~16 triangles
void addLowPolyAcacia(MeshBuilder& mb, float ox, float oz, float s, float yaw) {
    const ColorE trunk{116, 92, 64, 0};
    const ColorE canopy{128, 134, 68, 0};
    const ColorE canopyTop{152, 154, 82, 0};
    mb.addPrism(ox, -0.18f * s, oz, 0.12f * s, 0.08f * s, 1.18f * s, 5, trunk, yaw, false);
    mb.addPrism(ox, 0.98f * s, oz, 0.52f * s, 1.08f * s, 0.20f * s, 6, canopy, yaw, false);
    mb.addPrism(ox, 1.18f * s, oz, 1.08f * s, 0.72f * s, 0.16f * s, 6, canopyTop, yaw, true);
}

// Low-poly 3D Tropical Rainforest Canopy Tree (tall trunk + layered broad emerald domes): ~22 triangles
void addLowPolyJungleTree(MeshBuilder& mb, float ox, float oz, float s, float yaw) {
    const ColorE trunk{104, 78, 54, 0};
    const ColorE deep{38, 96, 48, 0};
    const ColorE mid{54, 122, 56, 0};
    const ColorE bright{76, 146, 66, 0};
    mb.addPrism(ox, -0.18f * s, oz, 0.18f * s, 0.12f * s, 1.48f * s, 5, trunk, yaw, false);
    mb.addPrism(ox, 1.18f * s, oz, 0.68f * s, 0.98f * s, 0.42f * s, 6, deep, yaw, false);
    mb.addPrism(ox, 1.60f * s, oz, 0.98f * s, 0.45f * s, 0.52f * s, 6, mid, yaw, true);
    mb.addPrism(ox + std::cos(yaw) * 0.35f * s, 1.42f * s, oz + std::sin(yaw) * 0.35f * s,
                0.56f * s, 0.25f * s, 0.44f * s, 5, bright, yaw + 0.8f, true);
}

// Low-poly 3D East Asian Bamboo Clump (3 slender jade stalks + feathery crowns): ~18 triangles
void addLowPolyBamboo(MeshBuilder& mb, float ox, float oz, float s, float yaw) {
    const ColorE culm{124, 152, 74, 0};
    const ColorE leaf{72, 138, 66, 0};
    for (int i = 0; i < 3; ++i) {
        const float a = yaw + kTwoPi * static_cast<float>(i) / 3.0f;
        const float bx = ox + std::cos(a) * 0.24f * s;
        const float bz = oz + std::sin(a) * 0.24f * s;
        const float h = (1.55f + 0.32f * static_cast<float>(i)) * s;
        mb.addPrism(bx, -0.14f * s, bz, 0.07f * s, 0.05f * s, h, 4, culm, a, false);
        mb.addPrism(bx, h - 0.35f * s, bz, 0.38f * s, 0.0f, 0.68f * s, 4, leaf, a + 0.4f, false);
    }
}

// Low-poly 3D Temperate Deciduous Oak / Beech: ~18 triangles
void addLowPolyDeciduous(MeshBuilder& mb, float ox, float oz, float s, float yaw,
                         ColorE canopy, ColorE canopyLit) {
    const ColorE trunk{118, 88, 58, 0};
    mb.addPrism(ox, -0.18f * s, oz, 0.13f * s, 0.09f * s, 0.88f * s, 5, trunk, yaw, false);
    mb.addPrism(ox, 0.68f * s, oz, 0.44f * s, 0.72f * s, 0.46f * s, 6, canopy, yaw, false);
    mb.addPrism(ox, 1.14f * s, oz, 0.72f * s, 0.34f * s, 0.56f * s, 6, canopyLit, yaw, true);
}

// Low-poly 3D Coastal / Oasis Date Palm: ~18 triangles
void addLowPolyPalm(MeshBuilder& mb, float ox, float oz, float s, float yaw,
                    ColorE frondCol) {
    const ColorE trunk{148, 114, 78, 0};
    const float leanX = std::cos(yaw) * 0.28f * s;
    const float leanZ = std::sin(yaw) * 0.28f * s;
    mb.addPrism(ox, -0.18f * s, oz, 0.13f * s, 0.09f * s, 0.92f * s, 5, trunk, yaw, false);
    mb.addPrism(ox + leanX * 0.45f, 0.72f * s, oz + leanZ * 0.45f,
                0.09f * s, 0.07f * s, 0.95f * s, 5, shadeColor(trunk, 1.06f), yaw, true);

    const V3 crown{ox + leanX * 0.55f, 1.66f * s, oz + leanZ * 0.55f};
    constexpr int kFronds = 5;
    for (int i = 0; i < kFronds; ++i) {
        const float a = yaw + kTwoPi * static_cast<float>(i) / static_cast<float>(kFronds);
        const float ca = std::cos(a), sa = std::sin(a);
        const float px = -sa, pz = ca;
        const V3 mid{crown.x + ca * 0.48f * s, crown.y + 0.18f * s, crown.z + sa * 0.48f * s};
        const V3 tip{crown.x + ca * 0.96f * s, crown.y - 0.18f * s, crown.z + sa * 0.96f * s};
        const V3 sideL{mid.x + px * 0.18f * s, mid.y, mid.z + pz * 0.18f * s};
        const V3 sideR{mid.x - px * 0.18f * s, mid.y, mid.z - pz * 0.18f * s};
        mb.pushTri(crown, sideL, sideR, shadeColor(frondCol, 1.08f));
        mb.pushTri(sideL, tip, sideR, frondCol);
    }
}

// Low-poly 3D Faceted Rock Outcrop / Sea Stack: ~12-20 triangles
void addLowPolyRock(MeshBuilder& mb, float ox, float oz, float rx, float h, float yaw,
                    ColorE rockCol, ColorE accentCol, bool twinCrag) {
    mb.addPrism(ox, -0.35f, oz, rx, rx * 0.34f, h + 0.35f, 5, rockCol, yaw, true);
    if (twinCrag) {
        const float dx = std::cos(yaw + 0.9f) * rx * 0.72f;
        const float dz = std::sin(yaw + 0.9f) * rx * 0.72f;
        mb.addPrism(ox + dx, -0.35f, oz + dz, rx * 0.68f, rx * 0.22f, h * 0.62f + 0.35f,
                    5, accentCol, yaw + 1.1f, true);
    }
}

enum class FloraZone : uint8_t {
    BarrenDesert = 0,       // Hyper-arid: zero trees, sparse wind-carved sandstone rocks
    AlpineOrPolar,          // Above treeline / freezing: zero trees, granite/ice crags
    OpenSteppe,             // Cool dry plains: virtually treeless
    RiverOasisPalms,        // Fertile date-palm corridor along desert/arid rivers
    MediterraneanLowland,   // Cypress + Olive + Umbrella Stone Pine
    LevantCedarHighland,    // Broad flat-tiered Cedars of Lebanon
    TropicalSavanna,        // Sparse umbrella Acacias
    TropicalRainforest,     // Dense layered jungle canopies + humid coastal palms
    EastAsianHumid,         // Bamboo clumps + temperate/cedar mix
    TemperateBroadleaf,     // Rounded Oaks & Beeches
    BorealTaiga             // Narrow Spruce / Fir (snow-dusted when cold)
};

[[nodiscard]] FloraZone classifyFloraZone(const NatureContextSample& ctx) noexcept {
    const float lat = static_cast<float>(ctx.geo.latDeg);
    const float lon = static_cast<float>(ctx.geo.lonDeg);
    const float temp = ctx.temperature01;
    const float moist = ctx.moisture01;
    const float elevM = ctx.elevationMeters;
    const auto& s = ctx.chart;

    // 1. Polar & high alpine treeline cutoff (zero trees)
    if (temp < 0.17f || elevM > 2650.0f ||
        s.biomePrimary == eatscharted::BiomeId::GlacialIce) {
        return FloraZone::AlpineOrPolar;
    }

    // 2. River Oasis Override: fertile Date Palm corridors along Nile, Tigris, Euphrates, Jordan, etc.
    const bool nearMajorRiver = (s.sdfRiver < s.riverWidth + 3.8f);
    if (nearMajorRiver && temp > 0.48f && moist < 0.42f && elevM < 1100.0f) {
        return FloraZone::RiverOasisPalms;
    }

    // 3. Hard Hyper-Arid Desert cutoff (Sahara, Arabia, Sinai, Taklamakan, etc.): ZERO trees!
    if (moist < 0.16f) {
        return FloraZone::BarrenDesert;
    }

    // Regional flags
    const bool inMedLevant = (lat >= 28.5f && lat <= 44.5f && lon >= -10.5f && lon <= 49.0f);
    const bool inEastAsia  = (lat >= 20.0f && lat <= 42.0f && lon >= 100.0f && lon <= 146.0f);

    // 4. Mediterranean & Ancient Near East Highlands -> Cedars of Lebanon
    if (inMedLevant && elevM >= 720.0f && elevM <= 2150.0f && moist >= 0.24f && temp >= 0.28f) {
        return FloraZone::LevantCedarHighland;
    }

    // 5. Boreal / Subalpine conifer forests
    if (temp < 0.36f || elevM > 1450.0f) {
        return (moist >= 0.26f) ? FloraZone::BorealTaiga : FloraZone::OpenSteppe;
    }

    // 6. Tropical Rainforest / Monsoon
    if (temp > 0.68f && moist >= 0.56f) {
        return FloraZone::TropicalRainforest;
    }

    // 7. Mediterranean & Levant Lowlands / Hills -> Cypress, Olive & Stone Pine
    if (inMedLevant && moist >= 0.20f) {
        return FloraZone::MediterraneanLowland;
    }

    // 8. Hot Semi-Arid Savanna / Sahel -> Umbrella Acacias
    if (temp > 0.60f && moist < 0.38f) {
        return FloraZone::TropicalSavanna;
    }

    // 9. Cool/Warm Continental Dry Steppe -> Open treeless plains
    if (moist < 0.30f) {
        return FloraZone::OpenSteppe;
    }

    // 10. Humid East Asia -> Bamboo & Cedar groves
    if (inEastAsia && moist >= 0.42f) {
        return FloraZone::EastAsianHumid;
    }

    // 11. Temperate Broadleaf Woodlands & Meadows
    return FloraZone::TemperateBroadleaf;
}

} // namespace

void emitChunkNatureMeshes(
    std::vector<eatscharted::ChartVertex>& outVerts,
    const std::function<NatureContextSample(float, float)>& sampleContext,
    const std::vector<PoiClearanceZone>& clearanceZones,
    float minX,
    float maxX,
    float minZ,
    float maxZ,
    uint32_t worldSeed) {
    using eatscharted::BiomeId;
    namespace ChartFlags = eatscharted::ChartFlags;

    // 8m lattice keeps vertex count lean (~250-450 tris/chunk) and forms organic groves
    constexpr int kStep = 8;
    const int minGx = static_cast<int>(std::floor(minX / static_cast<float>(kStep))) * kStep;
    const int maxGx = static_cast<int>(std::ceil(maxX / static_cast<float>(kStep))) * kStep;
    const int minGz = static_cast<int>(std::floor(minZ / static_cast<float>(kStep))) * kStep;
    const int maxGz = static_cast<int>(std::ceil(maxZ / static_cast<float>(kStep))) * kStep;

    auto isBlockedByPoi = [&](float wx, float wz) noexcept -> bool {
        for (const auto& z : clearanceZones) {
            const float dx = wx - z.x;
            const float dz = wz - z.z;
            if (dx * dx + dz * dz < z.radius * z.radius) {
                return true;
            }
        }
        return false;
    };

    for (int gz = minGz; gz < maxGz; gz += kStep) {
        for (int gx = minGx; gx < maxGx; gx += kStep) {
            const uint32_t h = hashLattice(gx, gz, worldSeed);
            MiniRng rng(h);

            const float wx = static_cast<float>(gx) + rng.nextFloat(-3.2f, 3.2f);
            const float wz = static_cast<float>(gz) + rng.nextFloat(-3.2f, 3.2f);
            if (wx < minX || wx >= maxX || wz < minZ || wz >= maxZ) continue;
            if (isBlockedByPoi(wx, wz)) continue;

            const NatureContextSample ctx = sampleContext(wx, wz);
            const auto& s = ctx.chart;

            // Keep trade highways, river channels, and settlements completely uncluttered
            if (s.sdfRoad < 2.6f || s.sdfRiver < s.riverWidth + 1.3f ||
                (s.flags & ChartFlags::IsSettlement) != 0u) {
                continue;
            }

            const float yaw = rng.nextFloat(0.0f, kTwoPi);

            // 1. Offshore Faceted Sea Stacks & Coastal Reef Rocks (sparse, intentional accents)
            if ((s.flags & ChartFlags::IsWater) != 0u) {
                if (s.sdfCoast > -9.5f && s.sdfCoast < -1.8f && (h % 8u == 0u)) {
                    MeshBuilder mb{outVerts, wx, -0.04f, wz, 1.0f, 2.2f};
                    const float rx = rng.nextFloat(0.60f, 1.10f);
                    const float rh = rng.nextFloat(0.90f, 1.75f);
                    const ColorE basalt{116, 122, 126, 0};
                    const ColorE seaStone{148, 150, 144, 0};
                    addLowPolyRock(mb, 0.0f, 0.0f, rx, rh, yaw, basalt, seaStone, (h & 3u) != 0u);
                }
                continue;
            }

            const float baseY = std::max(0.05f, s.elevation);
            MeshBuilder mb{outVerts, wx, baseY, wz, 1.0f, 2.5f};

            // 2. Steep Badlands / High Ridge Crags (geology overrides foliage on sheer rocky ridges)
            if (s.biomePrimary == BiomeId::BadlandsCanyon || s.elevation > 5.6f) {
                if ((h % 6u == 0u) && s.elevation < 7.8f) {
                    const float rx = rng.nextFloat(0.58f, 1.00f);
                    const float rh = rng.nextFloat(0.75f, 1.48f);
                    const ColorE rockCol = (s.biomePrimary == BiomeId::BadlandsCanyon)
                        ? ColorE{172, 108, 72, 0} : ColorE{152, 154, 158, 0};
                    const ColorE rockAlt = (s.biomePrimary == BiomeId::BadlandsCanyon)
                        ? ColorE{196, 134, 92, 0} : ColorE{198, 202, 206, 0};
                    addLowPolyRock(mb, 0.0f, 0.0f, rx, rh, yaw, rockCol, rockAlt, (h & 1u) == 0u);
                }
                continue;
            }

            // 3. Climate- & Region-Native Flora Dispatch
            const FloraZone zone = classifyFloraZone(ctx);
            switch (zone) {
                case FloraZone::BarrenDesert: {
                    // ZERO trees in hyper-arid deserts! Only rare low wind-carved sandstone outcrops.
                    if ((h % 13u == 0u) && s.sdfCoast > 1.8f) {
                        const float rx = rng.nextFloat(0.50f, 0.85f);
                        const float rh = rng.nextFloat(0.35f, 0.78f);
                        addLowPolyRock(mb, 0.0f, 0.0f, rx, rh, yaw,
                                       {194, 158, 110, 0}, {216, 180, 132, 0}, (h & 1u) == 0u);
                    }
                    break;
                }

                case FloraZone::AlpineOrPolar: {
                    // Above treeline / glacial: angular granite or ice crags only.
                    if ((h % 7u == 0u) && s.elevation < 7.8f) {
                        const bool icy = (s.biomePrimary == BiomeId::GlacialIce);
                        const ColorE c1 = icy ? ColorE{174, 206, 224, 0} : ColorE{148, 152, 158, 0};
                        const ColorE c2 = icy ? ColorE{214, 234, 244, 0} : ColorE{216, 222, 228, 0};
                        addLowPolyRock(mb, 0.0f, 0.0f, rng.nextFloat(0.60f, 1.05f),
                                       rng.nextFloat(0.85f, 1.65f), yaw, c1, c2, (h & 1u) == 0u);
                    }
                    break;
                }

                case FloraZone::OpenSteppe: {
                    // Wide open plains: virtually treeless, rare subtle field boulder.
                    if ((h % 17u == 0u) && s.sdfCoast > 2.0f) {
                        addLowPolyRock(mb, 0.0f, 0.0f, rng.nextFloat(0.45f, 0.75f),
                                       rng.nextFloat(0.32f, 0.62f), yaw,
                                       {158, 152, 138, 0}, {178, 172, 156, 0}, false);
                    }
                    break;
                }

                case FloraZone::RiverOasisPalms: {
                    // Tightly hugged Date Palm clusters along fertile desert rivers (Nile, Euphrates, etc.)
                    if ((h % 2u == 0u)) {
                        const ColorE frond{92, 144, 64, 0};
                        const int count = (h % 3u == 0u) ? 2 : 1;
                        for (int i = 0; i < count; ++i) {
                            const float ox = (i == 0) ? 0.0f : rng.nextFloat(-0.95f, 0.95f);
                            const float oz = (i == 0) ? 0.0f : rng.nextFloat(-0.95f, 0.95f);
                            addLowPolyPalm(mb, ox, oz, rng.nextFloat(0.80f, 1.08f),
                                           yaw + static_cast<float>(i) * 2.3f, frond);
                        }
                    }
                    break;
                }

                case FloraZone::MediterraneanLowland: {
                    // Greece, Italy, Judea, Syria, Anatolia, Iberia: Cypress + Olive + Umbrella Stone Pine
                    const uint32_t mod = (ctx.moisture01 > 0.38f) ? 3u : 5u;
                    if ((h % mod == 0u) && s.sdfCoast > 1.2f) {
                        const int count = (ctx.moisture01 > 0.42f) ? 3 : 2;
                        for (int i = 0; i < count; ++i) {
                            const float ang = yaw + kTwoPi * static_cast<float>(i) / static_cast<float>(count);
                            const float r = (i == 0) ? 0.0f : rng.nextFloat(0.85f, 1.55f);
                            const float ts = rng.nextFloat(0.78f, 1.12f);
                            const uint32_t species = (h >> (i * 3u)) % 5u;
                            if (species == 0u || species == 1u) {
                                addLowPolyOlive(mb, std::cos(ang) * r, std::sin(ang) * r, ts, ang);
                            } else if (species == 2u || species == 3u) {
                                addLowPolyCypress(mb, std::cos(ang) * r, std::sin(ang) * r, ts, ang);
                            } else {
                                addLowPolyStonePine(mb, std::cos(ang) * r, std::sin(ang) * r, ts, ang);
                            }
                        }
                    }
                    break;
                }

                case FloraZone::LevantCedarHighland: {
                    // Mount Lebanon, Taurus, Zagros: iconic layered Cedars of Lebanon
                    const uint32_t mod = (ctx.moisture01 > 0.36f) ? 2u : 4u;
                    if ((h % mod == 0u) && s.sdfCoast > 1.5f) {
                        const int count = (ctx.moisture01 > 0.40f) ? 3 : 2;
                        for (int i = 0; i < count; ++i) {
                            const float ang = yaw + kTwoPi * static_cast<float>(i) / static_cast<float>(count);
                            const float r = (i == 0) ? 0.0f : rng.nextFloat(0.95f, 1.65f);
                            const float ts = rng.nextFloat(0.82f, 1.18f);
                            if (i == 2 && ((h >> 5u) & 1u)) {
                                addLowPolyCypress(mb, std::cos(ang) * r, std::sin(ang) * r, ts * 0.92f, ang);
                            } else {
                                addLowPolyCedar(mb, std::cos(ang) * r, std::sin(ang) * r, ts, ang);
                            }
                        }
                    }
                    break;
                }

                case FloraZone::TropicalSavanna: {
                    // Sahel / East Africa / warm semi-arid: very sparse flat-topped Umbrella Acacias
                    if ((h % 7u == 0u) && s.sdfCoast > 1.8f) {
                        const int count = (h % 14u == 0u) ? 2 : 1;
                        for (int i = 0; i < count; ++i) {
                            const float ox = (i == 0) ? 0.0f : rng.nextFloat(-1.2f, 1.2f);
                            const float oz = (i == 0) ? 0.0f : rng.nextFloat(-1.2f, 1.2f);
                            addLowPolyAcacia(mb, ox, oz, rng.nextFloat(0.82f, 1.14f),
                                             yaw + static_cast<float>(i) * 1.9f);
                        }
                    }
                    break;
                }

                case FloraZone::TropicalRainforest: {
                    // Humid tropical coasts -> palms; inland -> dense multi-tiered Jungle Canopies
                    if (s.sdfCoast > 0.6f && s.sdfCoast < 3.4f && (h % 3u == 0u)) {
                        addLowPolyPalm(mb, 0.0f, 0.0f, rng.nextFloat(0.88f, 1.16f), yaw, {84, 146, 62, 0});
                    } else if ((h % 2u == 0u) && s.sdfCoast > 1.4f) {
                        for (int i = 0; i < 3; ++i) {
                            const float ang = yaw + kTwoPi * static_cast<float>(i) / 3.0f;
                            const float r = (i == 0) ? 0.0f : rng.nextFloat(0.90f, 1.60f);
                            addLowPolyJungleTree(mb, std::cos(ang) * r, std::sin(ang) * r,
                                                 rng.nextFloat(0.84f, 1.22f), ang);
                        }
                    }
                    break;
                }

                case FloraZone::EastAsianHumid: {
                    if ((h % 3u == 0u) && s.sdfCoast > 1.5f) {
                        if ((h >> 4u) % 2u == 0u) {
                            addLowPolyBamboo(mb, 0.0f, 0.0f, rng.nextFloat(0.85f, 1.15f), yaw);
                        } else {
                            addLowPolyCedar(mb, 0.0f, 0.0f, rng.nextFloat(0.82f, 1.10f), yaw);
                        }
                    }
                    break;
                }

                case FloraZone::BorealTaiga: {
                    const bool snowy = (ctx.temperature01 < 0.24f || s.biomePrimary == BiomeId::SnowyTundra);
                    const uint32_t mod = snowy ? 4u : 2u;
                    if ((h % mod == 0u) && s.sdfCoast > 1.5f) {
                        const ColorE pineDark = snowy ? ColorE{72, 106, 94, 0} : ColorE{52, 96, 64, 0};
                        const ColorE pineTop  = snowy ? ColorE{216, 228, 234, 0} : ColorE{74, 120, 76, 0};
                        const int count = snowy ? 2 : 3;
                        for (int i = 0; i < count; ++i) {
                            const float ang = yaw + kTwoPi * static_cast<float>(i) / static_cast<float>(count);
                            const float r = (i == 0) ? 0.0f : rng.nextFloat(0.85f, 1.50f);
                            addLowPolyConifer(mb, std::cos(ang) * r, std::sin(ang) * r,
                                              rng.nextFloat(0.76f, 1.16f), ang, pineDark, pineTop);
                        }
                    }
                    break;
                }

                case FloraZone::TemperateBroadleaf: {
                    const bool denseWood = (ctx.moisture01 > 0.54f || s.biomePrimary == BiomeId::DeciduousWoodland);
                    const uint32_t mod = denseWood ? 2u : 5u;
                    if ((h % mod == 0u) && s.sdfCoast > 1.6f) {
                        const ColorE leafA = denseWood ? ColorE{68, 114, 54, 0} : ColorE{102, 142, 62, 0};
                        const ColorE leafB = denseWood ? ColorE{94, 142, 66, 0} : ColorE{128, 164, 74, 0};
                        const int count = denseWood ? 3 : 2;
                        for (int i = 0; i < count; ++i) {
                            const float ang = yaw + kTwoPi * static_cast<float>(i) / static_cast<float>(count);
                            const float r = (i == 0) ? 0.0f : rng.nextFloat(0.90f, 1.65f);
                            addLowPolyDeciduous(mb, std::cos(ang) * r, std::sin(ang) * r,
                                                rng.nextFloat(0.78f, 1.14f), ang, leafA, leafB);
                        }
                    }
                    break;
                }
            }
        }
    }
}

} // namespace increation
