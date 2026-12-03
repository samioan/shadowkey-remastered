#include "engine/pc_settings.h"

#include <cstdio>
#include <cstring>
#include <filesystem>

#include "graphics/backbuffer.h"

namespace sk {

namespace {

// Per-language labels, indexed like the engine's language (0 eng, 1 spa,
// 2 ger, 3 fre, 4 ita, 5 euk). The game's own string table has no text for
// settings it never had, so these are the port's -- written in Latin-1 so
// they draw in the same LatinBold12 face as every row around them.
struct Labels {
    const char* resolution;
    const char* frameRate;
    const char* original;
    const char* unlimited;
    const char* aspect;  // M120
    const char* fog;     // M123
    const char* off;     // M123
    const char* mouseLook;  // M125
    const char* renderer;   // M129
    const char* page;       // M133: the Options row and the page title
};
constexpr Labels kLabels[] = {
    {"Resolution", "Frame Rate", "Original", "Unlimited", "Aspect Ratio", "Fog", "Off", "Mouse Look", "Renderer", "Port Settings"},
    {"Resoluci\xf3n", "Fotogramas", "Original", "Ilimitado", "Formato", "Niebla", "No", "Vista rat\xf3n", "Render", "Ajustes de PC"},
    {"Aufl\xf6sung", "Bildrate", "Original", "Unbegrenzt", "Format", "Nebel", "Aus", "Mausblick", "Renderer", "PC-Einstellungen"},
    {"R\xe9solution", "Images/s", "Originale", "Illimit\xe9", "Format", "Brouillard", "Non", "Vue souris", "Rendu", "Options PC"},
    {"Risoluzione", "Fotogrammi", "Originale", "Illimitati", "Formato", "Nebbia", "No", "Visuale mouse", "Rendering", "Opzioni PC"},
    {"Resolution", "Frame Rate", "Original", "Unlimited", "Aspect Ratio", "Fog", "Off", "Mouse Look", "Renderer", "Port Settings"},
};

const Labels& LabelsFor(int language) {
    const int n = static_cast<int>(sizeof(kLabels) / sizeof(kLabels[0]));
    return kLabels[(language >= 0 && language < n) ? language : 0];
}

int Wrap(int value, int count) { return ((value % count) + count) % count; }

}  // namespace

int RenderScaleFor(const PcSettings& settings, int viewHeight) {
    const int scale = settings.resolutionScale();
    if (scale != kResolutionAuto) return scale;
    if (viewHeight <= 0) return 1;
    const int fit = (viewHeight + Backbuffer::kHeight - 1) / Backbuffer::kHeight;
    return fit < 1 ? 1 : (fit > kMaxRenderScale ? kMaxRenderScale : fit);
}

void GpuSceneSizeFor(const PcSettings& settings, int viewWidth, int viewportWidth,
                     int viewportHeight, int* width, int* height) {
    const int scale = settings.resolutionScale();
    int w = viewWidth, h = Backbuffer::kHeight;
    if (scale == kResolutionAuto) {
        if (viewportWidth > 0 && viewportHeight > 0) {
            w = viewportWidth;
            h = viewportHeight;
        }
    } else {
        w = viewWidth * scale;
        h = Backbuffer::kHeight * scale;
    }
    if (width) *width = w;
    if (height) *height = h;
}

int ViewWidthFor(const PcSettings& settings, int clientWidth, int clientHeight) {
    const int aspect = settings.aspect();
    if (aspect == kAspectOriginal) return Backbuffer::kWidth;
    double ratio = 0.0;
    if (aspect == kAspectAuto) {
        if (clientWidth <= 0 || clientHeight <= 0) return Backbuffer::kWidth;
        ratio = static_cast<double>(clientWidth) / clientHeight;
    } else {
        ratio = static_cast<double>(aspect / 100) / (aspect % 100);
    }
    const double wanted = Backbuffer::kHeight * ratio;
    if (wanted <= Backbuffer::kWidth) return Backbuffer::kWidth;
    // The extra width, split evenly between the two sides.
    int side = static_cast<int>((wanted - Backbuffer::kWidth) / 2.0 + 0.5);
    const int maxSide = (kMaxViewWidth - Backbuffer::kWidth) / 2;
    if (side > maxSide) side = maxSide;
    return Backbuffer::kWidth + 2 * side;
}

std::string AspectValueText(int aspect, int language) {
    if (aspect == kAspectOriginal) return LabelsFor(language).original;
    if (aspect == kAspectAuto) return "Auto";
    return std::to_string(aspect / 100) + ":" + std::to_string(aspect % 100);
}

std::string ResolutionValueText(int scale, int language) {
    if (scale == 1) return LabelsFor(language).original;
    if (scale == kResolutionAuto) return "Auto";
    return std::to_string(Backbuffer::kWidth * scale) + "x" +
           std::to_string(Backbuffer::kHeight * scale);
}

std::string FrameRateValueText(int fps, int language) {
    if (fps == kFrameRateOriginal) return LabelsFor(language).original;
    if (fps == kFrameRateVSync) return "V-Sync";
    if (fps == kFrameRateUnlimited) return LabelsFor(language).unlimited;
    return std::to_string(fps);
}

std::string FogValueText(int percent, int language) {
    if (percent == kFogOriginal) return LabelsFor(language).original;
    if (percent == 0) return LabelsFor(language).off;
    return std::to_string(percent) + "%";
}

std::string MouseLookValueText(int percent, int language) {
    if (percent == kMouseLookOff) return LabelsFor(language).off;
    return std::to_string(percent) + "%";
}

std::string RendererValueText(int renderer, int language) {
    if (renderer == kRendererGpu) return "Direct3D";
    if (renderer == kRendererGpuSmooth) return "D3D Smooth";
    return LabelsFor(language).original;
}

std::string PcSettingsStore::PageTitle(int language) const { return LabelsFor(language).page; }

PcSettingsStore::PcSettingsStore(std::string path) : path_(std::move(path)) {}

void PcSettingsStore::Set(const PcSettings& settings) {
    settings_ = settings;
    settings_.resolutionIndex = Wrap(settings_.resolutionIndex, kResolutionOptionCount);
    settings_.frameRateIndex = Wrap(settings_.frameRateIndex, kFrameRateOptionCount);
    settings_.aspectIndex = Wrap(settings_.aspectIndex, kAspectOptionCount);
    settings_.fogIndex = Wrap(settings_.fogIndex, kFogOptionCount);
    settings_.mouseLookIndex = Wrap(settings_.mouseLookIndex, kMouseLookOptionCount);
    settings_.rendererIndex = Wrap(settings_.rendererIndex, kRendererOptionCount);
}

bool PcSettingsStore::Load() {
    if (path_.empty()) return false;
    FILE* f = nullptr;
#ifdef _WIN32
    if (fopen_s(&f, path_.c_str(), "r") != 0 || !f) return false;
#else
    f = std::fopen(path_.c_str(), "r");
    if (!f) return false;
#endif
    char line[128];
    while (std::fgets(line, sizeof(line), f)) {
        char key[64] = {};
        int value = 0;
        // MSVC's sscanf_s wants the string buffer's size after each %s-like
        // conversion; plain sscanf on POSIX does not take it.
#ifdef _WIN32
        const int scanned =
            sscanf_s(line, " %63[^= ] = %d", key, static_cast<unsigned>(sizeof(key)), &value);
#else
        const int scanned = std::sscanf(line, " %63[^= ] = %d", key, &value);
#endif
        if (scanned != 2) {
            continue;
        }
        // Stored as the option's *value* (a scale, a rate), not its index,
        // so reordering or extending the option lists never reinterprets an
        // existing file.
        if (std::strcmp(key, "resolution") == 0) {
            for (int i = 0; i < kResolutionOptionCount; ++i) {
                if (kResolutionScales[i] == value) settings_.resolutionIndex = i;
            }
        } else if (std::strcmp(key, "framerate") == 0) {
            for (int i = 0; i < kFrameRateOptionCount; ++i) {
                if (kFrameRates[i] == value) settings_.frameRateIndex = i;
            }
        } else if (std::strcmp(key, "aspect") == 0) {  // M120
            for (int i = 0; i < kAspectOptionCount; ++i) {
                if (kAspectRatios[i] == value) settings_.aspectIndex = i;
            }
        } else if (std::strcmp(key, "fog") == 0) {  // M123
            for (int i = 0; i < kFogOptionCount; ++i) {
                if (kFogDensities[i] == value) settings_.fogIndex = i;
            }
        } else if (std::strcmp(key, "mouselook") == 0) {  // M125
            for (int i = 0; i < kMouseLookOptionCount; ++i) {
                if (kMouseLookSensitivities[i] == value) settings_.mouseLookIndex = i;
            }
        } else if (std::strcmp(key, "renderer") == 0) {  // M129
            for (int i = 0; i < kRendererOptionCount; ++i) {
                if (kRenderers[i] == value) settings_.rendererIndex = i;
            }
        }
    }
    std::fclose(f);
    return true;
}

bool PcSettingsStore::Save() const {
    if (path_.empty()) return false;
    std::error_code ec;
    const std::filesystem::path parent = std::filesystem::path(path_).parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent, ec);
    FILE* f = nullptr;
#ifdef _WIN32
    if (fopen_s(&f, path_.c_str(), "w") != 0 || !f) return false;
#else
    f = std::fopen(path_.c_str(), "w");
    if (!f) return false;
#endif
    std::fprintf(f,
                 "# Shadowkey PC port display settings (the Options screen's PC rows).\n"
                 "# resolution: 1 = original 176x208, 0 = auto (follow the window), 2..6 = "
                 "that multiple\n"
                 "# framerate: 25 = original, -1 = v-sync, 0 = unlimited, else frames a second\n"
                 "# aspect: 0 = original, -1 = auto (fill the window), else w*100+h "
                 "(1609 = 16:9)\n"
                 "# fog: density in percent of the original, 100 = original, 0 = off\n"
                 "# mouselook: mouse sensitivity in percent, 0 = off (the mouse only attacks)\n"
                 "# renderer: 0 = original (software), 1 = Direct3D 11, 2 = Direct3D 11 with "
                 "smooth textures\n"
                 "resolution=%d\nframerate=%d\naspect=%d\nfog=%d\nmouselook=%d\nrenderer=%d\n",
                 settings_.resolutionScale(), settings_.frameRate(), settings_.aspect(),
                 settings_.fogPercent(), settings_.mouseLookPercent(), settings_.renderer());
    std::fclose(f);
    return true;
}

std::string PcSettingsStore::RowText(int row, int language) const {
    const Labels& labels = LabelsFor(language);
    if (row == kRowResolution) {
        return std::string(labels.resolution) + ": " +
               ResolutionValueText(settings_.resolutionScale(), language);
    }
    if (row == kRowFrameRate) {
        return std::string(labels.frameRate) + ": " +
               FrameRateValueText(settings_.frameRate(), language);
    }
    if (row == kRowAspect) {
        return std::string(labels.aspect) + ": " + AspectValueText(settings_.aspect(), language);
    }
    if (row == kRowFog) {
        return std::string(labels.fog) + ": " + FogValueText(settings_.fogPercent(), language);
    }
    if (row == kRowMouseLook) {
        return std::string(labels.mouseLook) + ": " +
               MouseLookValueText(settings_.mouseLookPercent(), language);
    }
    if (row == kRowRenderer) {
        // What is drawing, not only what was asked for: without Direct3D 11
        // the choice is kept in the file and the row says Original.
        const int shown = gpuUnavailable_ ? kRendererSoftware : settings_.renderer();
        return std::string(labels.renderer) + ": " + RendererValueText(shown, language);
    }
    return std::string();
}

void PcSettingsStore::Cycle(int row, int delta) {
    if (row == kRowResolution) {
        settings_.resolutionIndex = Wrap(settings_.resolutionIndex + delta, kResolutionOptionCount);
    } else if (row == kRowFrameRate) {
        settings_.frameRateIndex = Wrap(settings_.frameRateIndex + delta, kFrameRateOptionCount);
    } else if (row == kRowAspect) {
        settings_.aspectIndex = Wrap(settings_.aspectIndex + delta, kAspectOptionCount);
    } else if (row == kRowFog) {
        settings_.fogIndex = Wrap(settings_.fogIndex + delta, kFogOptionCount);
    } else if (row == kRowMouseLook) {
        settings_.mouseLookIndex = Wrap(settings_.mouseLookIndex + delta, kMouseLookOptionCount);
    } else if (row == kRowRenderer) {
        settings_.rendererIndex = Wrap(settings_.rendererIndex + delta, kRendererOptionCount);
        gpuUnavailable_ = false;  // asked again: let the game try again
    } else {
        return;
    }
    Save();
}

}  // namespace sk
