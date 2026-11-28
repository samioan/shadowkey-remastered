#pragma once

// Loads the 3D model resource archive (system/apps/6r51/models.idx +
// models.huge, docs/MODEL_FORMAT.md, verified byte-for-byte against all
// 226 non-empty real entries by tools/parse_model_resource.py) and
// parses individual model resources on demand.
//
// M28: **all** animation frames are now kept (M8 kept only frame 0, so
// every creature rendered as a static resting-pose statue), along with the
// per-model animation clip table -- see AnimationClip below.

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace sk {

struct ModelVertex {
    int16_t x = 0, y = 0, z = 0;
};

struct ModelUv {
    uint16_t u = 0, v = 0;
};

struct ModelFace {
    int16_t vA = 0, vB = 0, vC = 0;
    int16_t uA = 0, uB = 0, uC = 0;
};

// One named animation range, from the resource's trailer.
//
// **Decoded this session against real data**, resolving what
// docs/MODEL_FORMAT.md flagged as unresolved ("the trailer's purpose ...
// is unresolved -- flagged as an open follow-up"). The trailer is always a
// whole number of 6-byte records, and each record is
// `(startFrame u16, endFrame u16, rate u16)`:
//
//   entry 18  (57 frames, 4 clips): (0,11,3) (11,22,10) (22,42,10) (42,57,10)
//   entry 59 (157 frames, 9 clips): (0,1,10) (1,19,10) ... (135,157,1)
//   entry 20 (144 frames, 11 clips): (0,1,10) (1,22,10) ... (138,144,10)
//
// The records **exactly partition** `[0, frameCount)` -- each one's start
// is the previous one's end, and the last end equals the header's own
// frame count -- in every animated entry in the archive, which is what
// pins this down rather than leaving it a guess. The clip *count* also
// matches how real scripts index them: `arat.s` names clips 0-3 and its
// model carries 4; the monsters that name clip 8 resolve to models with 9
// or 11. That is exactly what `SetIdleAnimation`/`SetWalkAnimation`/
// `SetSwingAnimation`/`SetDeathAnimation`/`PlayAnimation` pass.
//
// **`rate`'s units, resolved (M52).** The consumer is the engine's own
// clip starter, `FUN_100655a8`, which reads exactly this record out of the
// model and converts the field before storing it on the object:
//
//     internalRate = clipRate * 384          // and `if (clipRate == 10)
//                                            //  internalRate = 0xf00` --
//                                            //  the same value, taken as
//                                            //  a shortcut for the common
//                                            //  case
//
// The animation tick (`FUN_10065438`) then advances an 8.8 fixed-point
// frame cursor by `(dt * internalRate) >> 8`, where `dt` is the engine's
// frame delta in 8.8 fixed-point **seconds** (`elapsedMs * 256 / 1000`,
// clamped to [4, 64] i.e. 15.6..250 ms). Substituting, one second of real
// time advances the cursor by `internalRate`, and a frame is 256 cursor
// units, so:
//
//     framesPerSecond = internalRate / 256 = clipRate * 1.5
//
// So the field is **not** frames per second: it is frames per second in
// units of 1.5, and the file's overwhelmingly common value of 10 means
// **15 fps**, not 10. kRateToFps below is that 1.5, and it is why this
// port's playback was a third too slow everywhere.
struct AnimationClip {
    int startFrame = 0;
    int endFrame = 0;  // exclusive
    int rate = 10;     // in units of 1.5 fps -- see kRateToFps
    int frameCount() const { return endFrame - startFrame; }
    // The clip's real playback speed, frames per second.
    float fps() const { return static_cast<float>(rate) * 1.5f; }
};

// `AnimationClip::rate` -> frames per second. See the comment above: the
// engine multiplies the field by 384 into an 8.8-per-second cursor rate,
// and 384/256 is 1.5.
constexpr float kRateToFps = 1.5f;

struct Model {
    // All frames back to back: `frameCount * vertsPerFrame` entries, so
    // frame N's vertices start at `N * vertsPerFrame`. Use VertexAt().
    std::vector<ModelVertex> vertices;
    std::vector<ModelUv> uvs;
    std::vector<ModelFace> faces;
    int skinCount = 0;
    int width = 0, height = 0;
    int frameCount = 1;
    int vertsPerFrame = 0;
    std::vector<AnimationClip> clips;
    // Frame 0's local-space vertical extent (local Y is the model's up
    // axis -- see render3d/zone_renderer.h's Y-up finding). Used to tell a
    // rat or spider from a person without hardcoding a creature list.
    int16_t minLocalY = 0, maxLocalY = 0;
    // M141: the squared distance from the model's own origin to its
    // furthest vertex, taken over **every** animation frame. SubmitModel
    // rotates a placement about that origin, and a rotation leaves a radius
    // alone, so this one number bounds the model in any pose -- which is
    // what lets it skip a placement the whole view frustum misses (see the
    // cull at the top of SubmitModel). Squared so parsing needs no <cmath>.
    float boundsRadiusSq = 0.0f;
    // Height in raw world units at 1:1 scale.
    int localHeight() const { return maxLocalY - minLocalY; }

    // Vertex `vertexIndex` of frame `frameIndex`, with the frame clamped
    // into range (a static prop is 1 frame, so every caller can pass a
    // frame index unconditionally).
    const ModelVertex& VertexAt(int frameIndex, int vertexIndex) const;

    // The clip a script's animation number names, or nullptr if this model
    // doesn't carry that many.
    const AnimationClip* clip(int index) const {
        if (index < 0 || static_cast<size_t>(index) >= clips.size()) return nullptr;
        return &clips[static_cast<size_t>(index)];
    }

    // Raw 16bpp texel at (x,y) within skin `skinIndex` -- same 4-bit-per-
    // channel 0x0RGB convention as everything else in the engine's
    // framebuffer (docs/GRAPHICS_FORMAT.md), NOT palettized like the
    // zone wall/floor textures (world/zone.h's TexelAt/PaletteColor) --
    // models carry their own raw pixel data directly. Returns the
    // chroma-key value (0x0f0f) if out of range.
    uint16_t TexelAt(int skinIndex, int x, int y) const;

    std::vector<uint16_t> pixels;  // skinCount * width * height, row-major
};

class ModelArchive {
public:
    // scriptRoot e.g. ".../system/apps/6r51" -- reads models.idx/.huge
    // from it directly. Loads the whole (small, ~5MB) archive into
    // memory up front; individual resources are parsed lazily on first
    // GetModel() and cached (most zones reference only a fraction of the
    // 237 real entries).
    bool Load(const std::string& scriptRoot);

    // Returns nullptr for an out-of-range index, the zero-size "NULL.bin"
    // placeholder entries (see docs/ZONE_FORMAT.md's <zone>_models.txt
    // writeup -- typeId 0/"!NO_ENTITY" resolves to one of these), or a
    // resource too small to plausibly hold the 14-byte header.
    const Model* GetModel(int archiveIndex);

    int entryCount() const { return static_cast<int>(index_.size()); }

private:
    struct IndexEntry {
        uint32_t offset = 0, size = 0;
    };

    std::vector<IndexEntry> index_;
    std::vector<uint8_t> huge_;
    std::vector<std::unique_ptr<Model>> cache_;  // parallel to index_; null until parsed/found-empty
};

// Parses one already-decompressed MODEL_FORMAT.md resource blob into
// `out` -- the same per-resource logic ModelArchive::GetModel() uses for
// a models.huge slot, factored out so world/zone.h's skybox loader (a
// whole decompressed .zsk file, an ordinary resource of this same format,
// docs/ZONE_FORMAT.md) can reuse it without going through the archive's
// offset/size index. Returns false (state of `out` unspecified) if
// `blob`/`size` don't parse as a valid resource.
bool ParseModelResource(const uint8_t* blob, size_t size, Model& out);

// The skybox texture's fixed dimensions. `RoomFace_RasterizeTextured`
// (0x10055f38), the *only* rasterizer the skybox pipeline uses, addresses
// its texel with a hardcoded 256-wide row stride and an 8-bit row mask:
//
//     texel = *(u16*)(pixels + (((v & 0xff00) + ((u >> 8) & 0xff)) * 2))
//
// -- no shift/size class taken from the resource's texture header, unlike
// the actor pipeline (`Actor3D_TransformAndSubmitModel` derives one as
// log2(width), docs/MODEL_FORMAT.md). So for a `.zsk` the engine reads a
// single 256x256 skin regardless of what the header says, and every one of
// the 21 shipped files physically carries exactly that: 131072 bytes of
// texels between the 8-byte texture header and the 6-byte clip trailer.
constexpr int kSkyboxSkinWidth = 256;
constexpr int kSkyboxSkinHeight = 256;

// Parses a decompressed `<zone>.zsk` skybox resource (M70). Identical to
// ParseModelResource except that the texture is taken the way the engine's
// skybox rasterizer takes it -- one 256x256 skin at the fixed offset above
// -- instead of from the resource's own texture header.
//
// This is not pedantry: nine of the 21 zones (the interior ones -- see
// docs/ZONE_FORMAT.md) ship a `.zsk` whose texture header reads
// `skinCount=256, width=256, height=0`, which by the header's own arithmetic
// describes *zero* pixels. Reading it that way makes the port draw nothing
// where the real engine draws a 256x256 skin of solid black texels, i.e. an
// interior's deliberately blank sky. The bytes are there in the file either
// way; only the header disagrees with them.
bool ParseSkyboxResource(const uint8_t* blob, size_t size, Model& out);

}  // namespace sk
