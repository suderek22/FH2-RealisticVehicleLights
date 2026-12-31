# FH2 RealisticVehicleLights

![RealisticVehicleLights for Forza Horizon 2](assets/RealisticVehicleLights.png)

**More natural headlight beams. Shadows from cars, scenery and roadside objects. One DLL to install.**

RealisticVehicleLights improves nighttime driving in Forza Horizon 2 running through Azimuth. It combines a European-style asymmetric headlight pattern with optional headlight shadows, using the game's own lighting system rather than a screen-space overlay.

## Features

### European-style headlight beams

- A sharper upper cutoff, lower on the left to reduce light toward oncoming traffic.
- A raised right-hand side to illuminate the roadside, inspired by European headlights for **right-hand traffic**.
- A brighter main illumination area with softer foreground and peripheral light, instead of a uniformly bright circular spotlight.
- Separate left and right lamps whose projected patterns overlap naturally.
- Illumination projected onto actual road and world geometry, following the vehicle's lamp positions and movement.

The mod changes the shared beam textures, not every car's lighting configuration. Vehicle-specific colors, activation, positioning and stock beam ranges remain intact. The replacement covers **353 of the 354 stock cars**; custom cars using these shared projectors benefit too. Cars with their own projector textures keep their existing beam shape.

This is an **ECE-inspired visual effect**, not a certified headlight simulation. It does not add new road materials or artificially extend every car's headlight distance.

### Optional headlight shadows

Cars and environmental objects can block the headlights and cast shadows onto the road and world behind them. Choose how much scenery participates:

| Headlight shadows mode | What casts shadows |
| --- | --- |
| **Off** | No shadows from this mod; the improved beam textures remain. |
| **Cars only** | Player cars, traffic and parked cars. This is the default. |
| **Cars and world** | Cars plus world geometry, buildings, terrain, trees and fences/barriers. |
| **Cars, world and props** | Adds roadside and destructible details such as lamp posts, road signs, chairs and flower pots. Most demanding mode. |

Trees, fences and most roadside objects now cast at useful distances. **Some specific signs still do not cast correctly**; object coverage depends on the game's meshes and rendering paths.

### Adjustable halogen brightness

The **Halogen headlight brightness** slider reduces the intensity of warm-colored headlamps. Its default is **75%**, adjustable from **30% to 100%**.

Bluish xenon and LED lamps are left unchanged. Detection is based on the lamp preset's color, so another mod that changes that color can also change which lamps are treated as halogen.

### Single-DLL installation

Both beam textures are baked into the DLL. At startup, the mod registers them with FH2 Mod Platform, which installs them into `Mount\mediaoverride`.

**You do not need separate textures, Python, build tools or a preconfigured INI. No stock game files are edited.**

## Requirements

- Windows x64 and **Azimuth**.
- Forza Horizon 2's **24 November 2015 Xbox One build** supported by Azimuth.
- [FH2 Mod Platform](https://github.com/Trinculo54/FH2-Mod-Platform) **2.8.0 or newer**.

This is an Azimuth mod, not a mod for the Xbox 360 version or a console installation.

## Installation

1. Close the game.
2. Obtain `FH2RealisticVehicleLights.dll` from the mod's distributed build.
3. Copy it into the **`fh2-mods` folder beside Azimuth**, replacing an older copy if present:

   ```text
   azimuth\
     fh2-mods\
       FH2RealisticVehicleLights.dll
   ```

4. Start the game through Azimuth.
5. Open the **Mods** menu and find **FH2 Realistic Vehicle Lights**.
6. Select your preferred **Headlight shadows** mode. For the fullest effect, choose **Cars, world and props**.

Settings are saved in `FH2RealisticVehicleLights.ini` next to the DLL. Existing settings are retained when upgrading.

The platform protects paths already claimed by another loaded mod. If you previously installed these projector textures manually, it keeps a `.bak` copy before replacing them. Installation failures and conflicts are reported in the platform logs.

The mod also enables the platform's GitHub release update check. Update notices depend on newer releases being published.

## Settings and other shadow mods

Most settings are available directly in the Mods menu:

| Setting | Purpose | Restart required? |
| --- | --- | --- |
| **Native headlight shadows** | Controls whether this mod installs its native shadow hooks and patches. | **Yes** |
| **Headlight shadows** | Selects one of the four casting modes above. Hidden when native shadows are disabled. | No |
| **Halogen headlight brightness** | Adjusts warm headlamp intensity. | No |

### Using an RT shadow mod

Set **Native headlight shadows** to **Off**, then **restart the game**. Alternatively, set `NativeShadows=0` in the INI before starting.

This stops RealisticVehicleLights from installing its shadow hooks and patches, leaving that part of the lighting pipeline to the other mod. The improved beam textures and halogen brightness adjustment remain active.

**This is different from choosing Headlight shadows > Off:** that mode only disables visible shadow casting while this mod's native shadow implementation stays installed.

Halogen dimming still uses one setup hook, without changing shadow types. A mod hooking that exact location may still conflict; disabling native shadows is not a guarantee of compatibility with every RT implementation.

### Advanced INI settings

Close the game before editing the INI. This example shows the current defaults:

```ini
[Shadows]
NativeShadows=1
Mode=1
PropShadowDistance=100
GroupShadowRange=1.0
PropGroupShadowRange=3.0
GroupCullBand=2
ShadowDepthBias=0.025
ShadowMapSize=2048

[Beams]
HalogenIntensity=0.75
```

| Key | Meaning |
| --- | --- |
| `NativeShadows` | `1` enables this mod's native shadow implementation; `0` leaves it disabled. Requires restart. |
| `Mode` | `0` Off, `1` Cars only, `2` Cars and world, `3` Cars, world and props. |
| `PropShadowDistance` | Distance limit for eligible props, in meters: **10-1000**, default **100**. Does not extend the visible headlight beam. |
| `GroupShadowRange` | Grouped-object shadow LOD distance scale: **0.5-8**, default **1.0**. Larger values can increase rendering cost. |
| `PropGroupShadowRange` | Separate scale for kind-2 groups: **0.5-8**, default **3.0**. Not a universal lamp-post or sign distance control. |
| `GroupCullBand` | Object LOD band: **2** is the main-camera band and recommended default. **1**, **0** and **4** are legacy diagnostic alternatives. Requires restart. |
| `ShadowDepthBias` | Helps suppress striped self-shadowing: **0-0.2**, default **0.025**. Too much can detach shadows from their objects. |
| `ShadowMapSize` | Shadow resolution: **1024**, **2048** or **4096**. Default **2048**. Higher values use more VRAM and GPU time. Requires restart. |
| `HalogenIntensity` | Warm headlamp brightness multiplier: **0.3-1.0**, default **0.75**. |

## Compatibility and limitations

- **BetterBlinkers:** this mod does not change indicator controllers. However, indicator projections that reuse a headlight texture inherit the new beam shape.
- **PimpMyBulbs:** lamp color and lens/glow controls are not replaced. Its color changes can affect halogen detection.
- Compatibility with those mods was checked against their code; combined gameplay testing is still recommended.
- This mod uses **native shadow maps, not ray tracing**. The game supports up to **four nearest shadow-enabled spotlights**, so dense traffic can compete for those slots.
- Headlight shadows appear on the road and world, but free-roam car paint does not receive these spot shadows. Vehicle glass also blocks light in this rendering path.
- Shadow softness comes from the game's filtering, not a physically simulated lamp size.
- More casters and larger shadow maps can lower performance, particularly in busy areas. Try **Cars only** or a lower `ShadowMapSize` if needed.
- The single-DLL resource build and offline tests pass; startup extraction and mod combinations still need gameplay verification.

## Troubleshooting

**The mod does not appear in the Mods menu:** check that the DLL is in Azimuth's `fh2-mods` folder, FH2 Mod Platform is installed and up to date, and the game build is supported.

**Beams still look stock:** check `fh2-mods\platform-logs` for a texture installation failure or another mod claiming the same projector files. Successful installation logs: `Both embedded European headlight beams are installed through mediaoverride.`

**Shadows are missing:** enable Native headlight shadows, restart, and choose a casting mode other than Off. Use Cars, world and props for roadside clutter. Some individual signs remain unsupported.

**Striped shadows:** start with `ShadowDepthBias=0.025`. Avoid large increases unless necessary.

**Lower FPS:** reduce the casting mode or shadow resolution before increasing distance settings.

## Uninstall

Close the game and remove `FH2RealisticVehicleLights.dll`. You can also remove its INI if you no longer want the saved settings.

On the next startup, FH2 Mod Platform cleans up this mod's registered texture overrides. Manually backed-up `.bak` files are **not automatically restored**; restore them yourself if you want those older overrides back.

## Building from source

Players can skip this section. Developers need Windows x64, x64 LLVM-MinGW Clang, CMake, Ninja and the platform headers:

```powershell
cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DFH2_PLATFORM_INCLUDE_DIR='<platform-include>'
cmake --build build
```

The generated beam textures in `assets` are included as DLL resources; a normal build does not need Python.

To regenerate them, install Python 3 and `etcpak`, then write to a **new output directory**:

```powershell
pip install etcpak
python vehicle_lights.py build out\regenerated
```

Copy the generated left and right projectors into `assets/headlight_l.swatchbin` and `assets/headlight_r.swatchbin`, respectively, then rebuild. `python vehicle_lights.py preview out\low-beam.png` produces a preview.

Tests:

```powershell
cmake -S . -B build -DRVL_BUILD_TESTS=ON
cmake --build build
ctest --test-dir build --output-on-failure
python -m unittest discover -s tests
```

Engine references: [Cars](https://fh2mods.com/developers/docs/guide/14-cars) and [Rendering, Lights and Post-processing](https://fh2mods.com/developers/docs/guide/17-rendering).
