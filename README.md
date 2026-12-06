# Screen Filter — WildGian — v1.0.0

Final release source, based on the hardware-tested v0.99.1. All four reversible GamePad presets are retained. The final menu layout still needs confirmation on hardware.

## Menu

TV, GAMEPAD and SETTINGS have blank separator rows and padded titles. Horizontal alignment is estimated for the Aroma system font from the GamePad photograph, not measured on target hardware.

Enable plugin is the master switch; individual TV and GamePad choices and values remain stored when disabled. New installations default to master disabled, individual filters disabled, neutral colors and diagnostics disabled. Existing color keys, master state and storage namespace are preserved. Pre-0.99 configurations with an existing TV or DRC toggle and no master key retain the former master-enabled behavior. TV hardware gamma restoration uses the existing safe render-thread path. A fault latch remains active until plugin reload.

- Left/right: change selected numeric setting by 1 percentage point; holding repeats. L/R change it by -20/+20 points per press, clamped to the existing bounds. X resets it to 100%. Native Nintendo A/X glyphs are used for action hints.
- A on Enhanced GamePad - Preset 1, 2, 3 or 4: save all five GamePad values and its enable state on the first activation, enable GamePad Color and apply the chosen preset. Switching between presets never replaces the original backup. A or X on the active preset restores the original values and enable state; X on an inactive preset does nothing. Manual edits do not erase the backup. The active preset ID and backup are persisted; the old boolean active preset migrates to ID 1. Master enable is not changed by any preset.
- A on Reset color settings: reset all ten colors to neutral, clear the preset and restore its previous GamePad enable state if active.
- Numeric and preset values share one editing model, so custom menu callbacks display changes without closing the menu. The GPU configuration and storage are committed on menu close, using the existing safe rearm path.
- Diagnostics: default off. Turn on, close Aroma and reopen to see a snapshot; the menu is constructed on opening. Optional joint, fallback, saved-query, timing sample and missed-pass statistics are disabled when off. Safety time measurements, fault detection, mandatory render state and synchronization are never disabled. The timing numbers include waits and CPU submission, not isolated GPU execution. Zero sample means unavailable. Joint statistics reset at title boundaries; some samples also reset on menu rearm. First is the latched first failed GPU checkpoint (-90 joint fallback, TV negative stage IDs, DRC stage IDs minus 100).

| Setting | TV | GamePad |
|---|---|---|
| Saturation | 0–150 | 0–150 |
| Contrast | 80–130 | 80–130 |
| Gamma | 80–130 | 50–150 |
| Brightness | 50–150 | 50–150 |
| Black level | 80–120 | 80–120 |

## Preset values

| Preset | Saturation | Contrast | Gamma | Brightness | Black level |
|---|---:|---:|---:|---:|---:|
| 1 | 125 | 108 | 100 | 100 | 98 |
| 2 | 145 | 115 | 100 | 100 | 95 |
| 3 | 150 | 120 | 100 | 100 | 90 |
| 4 | 150 | 130 | 100 | 105 | 85 |

## Renderer changes

The GPU renderer, shader sources, Makefile, build script, menu callbacks and persistent settings model are unchanged from v0.99.1. This release makes no additional performance claims. Validated performance policy is fixed at compile time. Joint TV/DRC and TV scan descriptor reuse remain. Remove unexercised experimental cold direct, staging fence merging, shader specialization and vertex reuse. Keep the 13 original shader programs, normal presentation and safety synchronization. Temporary staging retirement after successful direct joint completion is retained. Old telemetry-only counters are represented by inert constexpr no-op objects where useful to preserve the established control-flow structure; optimized target output not yet inspected. No clock changes, new rendering pass, reduced resolution or frame skipping. Cosmetic HOME flash is deferred. No claim of exhausted performance potential.

## Build

Use the working Berkeley BIDS Binder environment: https://bids.mybinder.org/v2/gh/binder-examples/requirements/HEAD?urlpath=lab

Upload the ZIP in the home directory and execute:

```bash
cd "$HOME" && unzip -o WiiU-ScreenFilters-v1.0.0-source.zip && cd WiiU-ScreenFilters-v1.0.0 && bash build.sh
```

Output `screenfilters.wps`. Back up old WPS and configuration first. Replace only with console off; do not keep two active copies. Keep the existing JSON. Older performance keys are ignored, not necessarily deleted from existing storage. No target binary is included.

## Single acceptance session

Keep the same stable GPU clock and existing FULL values for comparison. Check author/version, the three spaced headings, A/X glyphs and L/R steps on one value, then compare the four presets on the same scene by closing Aroma after each selection (the GPU settings commit on close). Reopen and switch directly to the next preset. Finally A or X on the active preset restores personal colors; verify that the backup also survives a reboot if testing persistence. Check master off/on and diagnostics on. Close and reopen Aroma for diagnostic snapshots. With both filters enabled and original benchmark values restored, check Home and MK8 via SDCafiine, HOME/Aroma transitions, return to Home, FPS and GPU load with Papaya HUD. Record storage, GPU fault/First, Joint/fallback/saved queries, processing time and missed passes. Turn diagnostics off afterward. Stop and restore the backed-up 0.99.1 WPS and JSON if regression occurs. Other-title compatibility remains to be verified.

## Verification limits

Run `for t in tests/*.py; do python3 "$t" || exit 1; done`. TEST-RESULTS.txt records host test output. The new menu/storage tests compile extracted production functions with mocks, not the actual WUPS binary ABI. See TEST-RESULTS.txt for target build attempt. Host tests do not establish native glyph rendering or physical Latte behavior. No measured FPS improvement or hardware stability guarantee.
