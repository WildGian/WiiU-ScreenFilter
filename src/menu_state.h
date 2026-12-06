#pragma once
#include <array>
#include <algorithm>
#include <cstdint>

namespace screenfilter {
using Colors = std::array<int32_t, 5>;
inline constexpr Colors neutral{100,100,100,100,100};
inline constexpr std::array<Colors,4> presets{{
    {125,108,100,100,98}, {145,115,100,100,95},
    {150,120,100,100,90}, {150,130,100,105,85}
}};
inline constexpr bool validPreset(int32_t id) { return id>=1 && id<=static_cast<int32_t>(presets.size()); }
inline constexpr Colors minimumTV{0,80,80,50,80};
inline constexpr Colors maximumTV{150,130,130,150,120};
inline constexpr Colors minimumDRC{0,80,50,50,80};
inline constexpr Colors maximumDRC{150,130,150,150,120};
struct Settings {
    bool enabled=false, tv=false, drc=false, diagnostics=false;
    int32_t activePreset=0;
    bool previousDRC=false;
    Colors tvColors=neutral, drcColors=neutral, previous=neutral;
    bool effectiveTV() const { return enabled && tv; }
    bool effectiveDRC() const { return enabled && drc; }
    void restorePreset() {
        if (!validPreset(activePreset)) return;
        drcColors=previous; drc=previousDRC;
        activePreset=0; previous=neutral; previousDRC=false;
    }
    void togglePreset(int32_t id) {
        if (!validPreset(id)) return;
        if (activePreset==id) { restorePreset(); return; }
        if (!validPreset(activePreset)) { previous=drcColors; previousDRC=drc; }
        drcColors=presets[id-1]; drc=true; activePreset=id;
    }
    void resetColors() {
        if (validPreset(activePreset)) drc=previousDRC;
        tvColors=neutral; drcColors=neutral;
        activePreset=0; previous=neutral; previousDRC=false;
    }
    void normalize() {
        for (unsigned i=0;i<5;++i) {
            if (tvColors[i]<minimumTV[i] || tvColors[i]>maximumTV[i]) tvColors[i]=100;
            if (drcColors[i]<minimumDRC[i] || drcColors[i]>maximumDRC[i]) drcColors[i]=100;
            if (previous[i]<minimumDRC[i] || previous[i]>maximumDRC[i]) activePreset=0;
        }
        if (!validPreset(activePreset)) { activePreset=0; previous=neutral; previousDRC=false; }
    }
};
}
