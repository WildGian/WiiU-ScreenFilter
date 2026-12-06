<p align="center">
  <img src="banner.png" alt="Screen Filter by WildGian" width="100%">
</p>

<h1 align="center">Screen Filter</h1>

[![Release](https://img.shields.io/github/v/release/WildGian/WiiU-ScreenFilter)](https://github.com/WildGian/WiiU-ScreenFilter/releases/latest)
![Platform](https://img.shields.io/badge/platform-Wii%20U-009AC7)
![Environment](https://img.shields.io/badge/environment-Aroma-orange)
[![Downloads](https://img.shields.io/github/downloads/WildGian/WiiU-ScreenFilter/screenfilters.wps?color=brightgreen)](https://github.com/WildGian/WiiU-ScreenFilter/releases)
[![License](https://img.shields.io/github/license/WildGian/WiiU-ScreenFilter)](LICENSE)
![Developer](https://img.shields.io/badge/developer-WildGian-purple)

**Give your Wii U a more vibrant look.**

Screen Filter is an optimized Aroma plugin for Nintendo Wii U that allows independent color customization of the TV and GamePad displays.

Enhance your gaming experience with richer colors, deeper-looking blacks, improved contrast and four reversible OLED-inspired GamePad presets.

## Features

- Independent TV and GamePad color adjustments
- Global plugin enable/disable switch
- Five adjustable color parameters per display
- Four reversible Enhanced GamePad presets
- Optimized GPU renderer
- Automatic performance optimizations
- Optional performance diagnostics
- Persistent settings
- Native Aroma configuration menu
- Native Nintendo controller button icons
- No intentional resolution reduction or frame skipping

## Download

[![Download Screen Filter](https://img.shields.io/badge/DOWNLOAD-SCREEN%20FILTER-009AC7?style=for-the-badge&logo=github&logoColor=white)](https://github.com/WildGian/WiiU-ScreenFilter/releases/latest/download/screenfilters.wps)

Download the latest version of Screen Filter directly using the button above.

For previous versions, changelogs, source code and additional files, visit the [GitHub Releases](https://github.com/WildGian/WiiU-ScreenFilter/releases) page.

The compiled plugin will be available from the [GitHub Releases](https://github.com/WildGian/WiiU-ScreenFilter/releases) page.

## Installation

1. Make sure your Wii U is running Aroma.
2. Download `screenfilters.wps` from the Releases page.
3. Power off your Wii U.
4. Copy the file to:

   `SD:/wiiu/environments/aroma/plugins/`

5. Insert the SD card and start your console.
6. Open the Aroma plugin configuration menu by pressing L + D-Pad Down + Minus.
7. Select **Screen Filter**.
8. Set **Enable plugin** to True.
9. Enable the TV or GamePad filter and adjust the colors to your preference.

The plugin is disabled by default on a fresh installation.

## Visual previews

The following comparisons are offline simulations using the v1.0.0 shader formulas and original Mario Kart 8 screenshots. Actual display response may differ. These are not direct captures of the active filters or photographs of the physical GamePad display.

### Before / After

![Before and after — Electrodrome and Sunshine Airport](assets/before-after.png)

### Saturation control

From complete grayscale to vibrant colors, with fully adjustable saturation from 0% to 150%.

![Saturation control](assets/saturation-control.png)

### Enhanced GamePad presets

![Four Enhanced GamePad presets — DRC source capture](assets/gamepad-presets.png)

<details>
<summary>Show additional preset comparisons — Electrodrome</summary>

![Four Enhanced GamePad presets — TV source capture](assets/neon-presets.png)

</details>

## Configuration menu

Real photographs of the v1.0.0 native Aroma configuration menu, corrected for perspective and legibility. Menu values are unchanged. The diagnostics photograph shows the filters disabled, not a performance benchmark.

![TV controls, GamePad presets, settings and diagnostics](assets/configuration-menu.png)


## Color customization

All values are expressed as percentages. A value of 100% is neutral.

| Parameter | TV | GamePad |
|---|---:|---:|
| Saturation | 0–150% | 0–150% |
| Contrast | 80–130% | 80–130% |
| Gamma | 80–130% | 50–150% |
| Brightness | 50–150% | 50–150% |
| Black level | 80–120% | 80–120% |

## Enhanced GamePad presets

Choose between four progressively stronger color enhancement presets, designed to improve the visual appearance of the original Wii U GamePad display.

| Parameter | Preset 1 | Preset 2 | Preset 3 | Preset 4 |
|---|---:|---:|---:|---:|
| Saturation | 125% | 145% | 150% | 150% |
| Contrast | 108% | 115% | 120% | 130% |
| Gamma | 100% | 100% | 100% | 100% |
| Brightness | 100% | 100% | 100% | 105% |
| Black level | 98% | 95% | 90% | 85% |

- **Preset 1:** Subtle and natural color enhancement.
- **Preset 2:** Vibrant colors and stronger contrast.
- **Preset 3:** More pronounced OLED-inspired appearance.
- **Preset 4:** Maximum color intensity and contrast, with a higher risk of losing shadow and highlight detail.

Your previous personal settings are automatically preserved when activating a preset.

Switch freely between all four presets without losing your original configuration.

Press A or X on the active preset to deactivate it and restore your previous settings.

The preset selection and previous settings are preserved across console restarts.

These presets enhance the digital image but cannot reproduce the physical black levels of an OLED display.

## Controls

| Button | Action |
|---|---|
| D-Pad Left | Decrease value by 1 |
| D-Pad Right | Increase value by 1 |
| Hold Left/Right | Continuous adjustment |
| L | Decrease value by 20 |
| R | Increase value by 20 |
| X | Reset selected parameter to 100% |
| A | Apply or deactivate selected preset |
| X on active preset | Restore previous settings |
| B | Back |

Use **Reset color settings** to restore all color parameters to their neutral values.

Menu values are updated immediately. Changes are applied to the renderer when closing the Aroma configuration menu.

## Performance

Screen Filter includes several rendering optimizations designed to minimize processing overhead while preserving image quality:

- Shader and resource caching
- Optimized color calculations
- Joint TV/GamePad synchronization
- Reduced redundant GX2 calls
- Optimized temporary resource management
- Reduced CPU overhead
- Optional diagnostic sampling

All validated performance optimizations are enabled automatically.

No additional configuration is required.

Actual performance depends on the game, rendering workload, active filters and console configuration.

## Diagnostics

Diagnostics are disabled by default to minimize unnecessary processing.

When enabled, the plugin provides information about:

- Filter status
- Storage errors
- GPU faults
- Joint rendering passes
- Fallbacks
- Saved GPU queries
- Sampled processing times
- Missed rendering passes

Close and reopen the Aroma configuration menu to refresh the diagnostic snapshot.

Essential GPU safety checks remain active even when diagnostics are disabled.

## Compatibility

- Nintendo Wii U
- Aroma environment

Development builds have been tested in the Wii U Menu and Mario Kart 8, including transitions involving SDCafiine and the Aroma configuration menu.

Compatibility with every Wii U title has not been established.

A brief cosmetic flicker may occur during HOME menu transitions.

GPU overclocking is not required to use Screen Filter.

## Building from source

The repository includes the complete C++ source code, GLSL shaders, build script and host-side tests.

On a compatible Linux x86-64 environment, run:

```bash
bash build.sh
```

The build script downloads the required toolchain and compiles the shaders and plugin.

Output:

`screenfilters.wps`

Host-side tests can be executed with:

```bash
for t in tests/*.py; do python3 "$t" || exit 1; done
```

See `TEST-RESULTS.txt` for verification results and testing limitations.

## Feedback and bug reports

If you encounter any issues or compatibility problems, please open an issue on GitHub.

When reporting a problem, include:

- Game or application name
- Aroma version
- Screen Filter version
- Active color settings
- Diagnostic information, if available
- Description of the issue

## Credits

Developed by **WildGian**.

Special thanks to the developers of:

- [Aroma](https://github.com/wiiu-env/Aroma)
- [Wii U Plugin System](https://github.com/wiiu-env/WiiUPluginSystem)
- [devkitPro](https://github.com/devkitPro)
- [WUT](https://github.com/devkitPro/wut)
- [CafeGLSL](https://github.com/Exzap/CafeGLSL)
- [StyleMiiU](https://github.com/ThemeCafe/StyleMiiU-Plugin)
- [GamePad Auto Standby](https://github.com/Lynx64/GamepadAutoStandby)
- [HID to VPAD](https://github.com/Maschell/hid_to_vpad)

And the entire Wii U homebrew community.

---

**Screen Filter — Bring new colors to your Wii U.**

Developed with passion for the Wii U community.
