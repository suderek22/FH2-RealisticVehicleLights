# FH2 Realistic Vehicle Lights

An experimental Forza Horizon 2 mod for the 24 November 2015 Xbox One build running in Azimuth. It uses FH2's own two lamp projectors and world lighting, not a screen overlay or a stack of spotlights. The asymmetric mask is ECE-inspired for right-hand traffic, not a certified photometric profile.

## What changed in the lighting pipeline

- `Lights.bin` already gives the lamps independent transforms, LODs, animation and controller IDs. The mod leaves that file alone, including pop-up, pitch, suspension and damage behavior. In FH2 controller 17 can drive the normal headlamps; controller 37 is the separate high beam and is left unchanged.
- `LightPresets.bin` controls beam shape, attenuation, intensity and color. The two stock Xenon B paths are not empty: they use `/cars/_library/.../*.swatchpre`. The executable strips `.swatchpre`, prefixes `game:/media`, appends `.swatchbin` and asks the texture loader for the asset. The staging tool uses that same path convention for its own masks. Existing non-stock projector paths, shared presets used by unrelated controllers, and glows are left alone.
- The front mask has a flat low edge on the left, a 15-degree rightward kick-up, a concentrated lobe below the cutoff and a broader fill. The lateral and foreground fades are much softer than the upper edge. Each lamp applies the same road-side handedness, so both contribute to the cutoff. The optional rear mask shapes the existing red spill without adding new rear lights or changing the brake controller.
- The renderer still samples the mask on actual geometry. Stock range, vehicle-specific color and activation are retained for the headlights; attenuation uses native profile 5. Road materials, depth, camera, tone mapping and exposure remain the game's responsibility. This mod does not add custom retroreflective materials.
- FH2 can render a separate shadow map per spot, but free roam normally skips the spotlight shadow pass. The optional DLL enables the native setup and draw gates for shadow-enabled spots. It adds no maps beyond FH2's four nearest slots and leaves the native 1,024-pixel resolution alone.
- Each of the four shadow slots has caster bytes that become a draw mask (`game+0x11325A0`). The stock slot builds only the car bit, so only cars reached the map. With **Headlight world occlusion** on, the DLL also sets the world bit (`slot+0xC8`, mask bit 2). That bit makes the slot draw `TrackPresentation11` (`[[scene+8]+0x38]` vtable `+0x318`, `game+0x13A6A40`), which covers road surface, terrain, buildings, trees, walls and barriers. The engine's cull job already registers every queued slot as its own view (pass `13 + slot`, `game+0x135BF30`) and frustum-culls track objects into per-pass lists sized for 22 passes. So the world is drawn culled into the same depth map as the cars, not brute-forced. The bit is written just before the spot loop each frame while the feature is on, and cleared back to the stock mask when it's switched off.
- Each headlight that has shadow type 2 gets its own map from its own position and orientation. The left and right lamps therefore occlude independently and their shadows overlap naturally. The maps follow body pitch, steering and suspension because they use the lamp's live transform. Traffic, parked and player cars are drawn every frame through the existing car bit, so moving cars update continuously.

### What is not verified or implemented

The mask shape, car data and DLL build have offline checks. The world-caster path was traced in the shipped executable, covering the flag bytes, mask bits, the draw dispatch and the per-pass cull registration. It has not been observed in a running game yet. The texture's orientation, registration and appearance, the two headlight maps and moving traffic all still need gameplay validation.

Free-roam car paint does not sample spot shadow maps, so a car is shadowed on the road and world behind it but does not darken another car's body. Glass is drawn like the rest of the body, so windows block light. The penumbra comes from FH2's native map filtering, not from a lamp-size-dependent soft shadow. With more than four competing shadow-enabled lights, FH2 keeps the nearest four, so another car's lamps can take a slot. World occlusion draws extra geometry into up to four 1,024-pixel maps per frame; turn it off if frametime matters more.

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
   Omit `--rear` to keep the factory rear beam. The tool does not write into the game or ship stock car assets; for each input ZIP it writes only the patched `cars\<car>\LightPresets.bin`, the per-file layout Extra Options uses for files inside a ZIP. Merge the staged `mediaoverride` into a test installation's `Mount\mediaoverride`, backing up any matching overrides first. To revert, restore those backups or remove just the files added by this mod. Do not copy the files into stock `media`.
4. For the separate offline shadow experiment, add `--shadows` when staging and build the DLL with x64 LLVM-MinGW and the [FH2 Mod Platform headers](https://github.com/Trinculo54/FH2-Mod-Platform):
   ```powershell
   cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DFH2_PLATFORM_INCLUDE_DIR='<platform-include>'
   cmake --build build
   ```
   Install the DLL into the test Azimuth instance's `fh2-mods` directory. Under Mods, turn on **Headlight shadows** and optionally **Headlight world occlusion** (on by default once shadows are enabled). Values are saved in `FH2RealisticVehicleLights.ini` next to the DLL:
   ```ini
   [Shadows]
   Enabled=1
   WorldOcclusion=1
   ```
   If the supported game's instructions fail the byte check, the platform refuses either hook, or the shadow generator's vtable doesn't match, both features stay inactive.

## Compatibility and gameplay checks

BetterBlinkers adds projections for turn and reverse lamps; this mod doesn't change those controllers. PimpMyBulbs changes RGB and lens/glow parameters, which this mod leaves alone. The shadow DLL doesn't hook the color upload or indicator update sites. Compatibility was checked against their code, not in a combined gameplay session.

Before wider testing, aim both lamps at a wall about 25 m away and check that the step rises on the driver's right and the cutoff is above the hotspot. Compare dark road coverage, signs, lane markings and foreground exposure in the cockpit and chase cameras. Check a pop-up-lamp car, traffic moving across both beams, separate high beams, brakes, turn signals and a tinted car with both companion mods active. Test shadows and world occlusion on and off in the same scene and measure frametime. Check a traffic car crossing the beam, and a wall or tree line beside the road with nothing lit behind it. Also check which map slots are lost in dense traffic.

Run the offline checks with `python -m unittest discover -s tests -v`.

FH2 engine reference: Trinculo54's [Cars](https://fh2mods.com/developers/docs/guide/14-cars) and [Rendering, Lights and Post-processing](https://fh2mods.com/developers/docs/guide/17-rendering) chapters.
