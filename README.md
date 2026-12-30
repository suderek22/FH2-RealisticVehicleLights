# FH2 Realistic Vehicle Lights

An experimental Forza Horizon 2 mod for the 24 November 2015 Xbox One build running in Azimuth. It uses FH2's own two lamp projectors and world lighting, not a screen overlay or a stack of spotlights. The asymmetric mask is ECE-inspired for right-hand traffic, not a certified photometric profile.

## What changed in the lighting pipeline

- `Lights.bin` already gives the lamps independent transforms, LODs, animation and controller IDs. The mod leaves that file alone, including pop-up, pitch, suspension and damage behavior. In FH2 controller 17 can drive the normal headlamps; controller 37 is the separate high beam and is left unchanged.
- `LightPresets.bin` controls beam shape, attenuation, intensity and color. The two stock Xenon B paths are not empty: they use `/cars/_library/.../*.swatchpre`. The executable strips `.swatchpre`, prefixes `game:/media`, appends `.swatchbin` and asks the texture loader for the asset. The staging tool uses that same path convention for its own masks. Existing non-stock projector paths, shared presets used by unrelated controllers, and glows are left alone.
- The front mask has a flat low edge on the left, a 15-degree rightward kick-up, a concentrated lobe below the cutoff and a broader fill. The lateral and foreground fades are much softer than the upper edge. Each lamp applies the same road-side handedness, so both contribute to the cutoff. The optional rear mask shapes the existing red spill without adding new rear lights or changing the brake controller.
- The renderer still samples the mask on actual geometry. Stock range, vehicle-specific color and activation are retained for the headlights; attenuation uses native profile 5. Road materials, depth, camera, tone mapping and exposure remain the game's responsibility. This mod does not add custom retroreflective materials.
- FH2 can render a separate shadow map per spot, but free roam normally skips the spotlight shadow pass. The optional DLL enables the native setup and draw gates for shadow-enabled spots. It adds no maps beyond FH2's four nearest slots and leaves the native 1,024-pixel resolution alone.

### What is not verified or implemented

The mask shape, car data and DLL build have offline checks. The new texture's orientation, registration and appearance have not been verified in a running game. The community guide demonstrates a car casting onto the road from a placed spotlight; this project's two headlight shadow maps and moving traffic still need gameplay validation.

The stock free-roam spotlight caster list is car-only, and free-roam car paint does not sample the map. Buildings, trees, barriers and terrain do **not** gain headlight occlusion from this implementation. Transparent casters, distance-dependent penumbrae, and full geometry/material integration are not implemented. With more than four competing lights, FH2 can drop either lamp's map.

## Stage a local test

1. Generate the original 512×512 images with Python 3:
   ```powershell
   python vehicle_lights.py masks out\masks
   ```
2. In [FH2Tex](https://fh2mods.com/), use **New texture…** on `low-beam.png` and optionally `rear-spill.png`. Select **BC7, sRGB** and generate all mip levels. Keep the GUID that FH2Tex puts in each filename.
3. Generate an override from one or more local car ZIPs. If a car already has an override, use that ZIP as the input so its changes carry over. Use a new output directory for each run:
   ```powershell
   python vehicle_lights.py stage --front '<front-swatchbin>' --rear '<rear-swatchbin>' out\trial '<effective-car.zip>'
   ```
   Omit `--rear` to keep the factory rear beam. The tool does not write into the game or ship stock car assets; it generates a local replacement for each input ZIP. Merge the staged `mediaoverride` into a test installation's `Mount\mediaoverride`, backing up any matching overrides first. To revert, restore those backups or remove just the files added by this mod. Do not copy the files into stock `media`.
4. For the separate offline shadow experiment, add `--shadows` when staging and build the DLL with x64 LLVM-MinGW and the [FH2 Mod Platform headers](https://github.com/Trinculo54/FH2-Mod-Platform):
   ```powershell
   cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DFH2_PLATFORM_INCLUDE_DIR='<platform-include>'
   cmake --build build
   ```
   Install the DLL into the test Azimuth instance's `fh2-mods` directory. Toggle **Experimental car shadows** under Mods after loading. It defaults to off for each session. If the supported game's instructions fail the byte check or the platform refuses either hook, both features stay inactive.

## Compatibility and gameplay checks

BetterBlinkers adds projections for turn and reverse lamps; this mod doesn't change those controllers. PimpMyBulbs changes RGB and lens/glow parameters, which this mod leaves alone. The shadow DLL doesn't hook the color upload or indicator update sites. Compatibility was checked against their code, not in a combined gameplay session.

Before wider testing, aim both lamps at a wall about 25 m away and check that the step rises on the driver's right and the cutoff is above the hotspot. Compare dark road coverage, signs, lane markings and foreground exposure in the cockpit and chase cameras. Check a pop-up-lamp car, traffic moving across both beams, separate high beams, brakes, turn signals and a tinted car with both companion mods active. Test shadows on and off in the same scene and measure frametime; check which map slots are lost in dense traffic.

Run the offline checks with `python -m unittest discover -s tests -v`.

FH2 engine reference: Trinculo54's [Cars](https://fh2mods.com/developers/docs/guide/14-cars) and [Rendering, Lights and Post-processing](https://fh2mods.com/developers/docs/guide/17-rendering) chapters.
