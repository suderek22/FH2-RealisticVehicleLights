# FH2 Realistic Vehicle Lights

An experimental Forza Horizon 2 mod for the 24 November 2015 Xbox One build running in Azimuth. It uses FH2's own two lamp projectors and world lighting, not a screen overlay or a stack of spotlights. The asymmetric mask is ECE-inspired for right-hand traffic, not a certified photometric profile.

## What changed in the lighting pipeline
- The mod is global and leaves every car file alone. 353 of the 354 stock cars point all four headlamp spots (two near lamps, two far lamps on controllers 13/17) at the same two shared projector textures, `Cars/_library/Textures/headlight_projections/swatches/headlight_beam_projection_xenon_b_{l,r}_<guid>.swatchbin`. The mod replaces only those two textures through `Mount\mediaoverride`, so stock cones (55-99 degrees), ranges (15-120 m), intensities, colors, attenuation profiles and `Lights.bin` transforms stay exactly as each car defines them. Modded cars that reference the stock projectors follow the same beam; a car pack with its own projector keeps it.
- The stock projector is a near-white disc with a soft top edge at about v = +0.22 (row ~200 of 512). The replacement keeps that aim and reach. It adds a sharp, flat cutoff on the left at the same height, a 15-degree kick-up on the right (up to +0.08), a hotspot just below the cutoff, a broad fill, a foreground that falls to about half, softer lateral edges, minimal leakage above the cutoff and a 1-texel blue/red fringe at the cutoff. Both lamps project the same pattern, so the two beams overlap into one asymmetric distribution. The first prototype replaced the stock cone, penumbra and profile and placed its cutoff much lower, which is why the beam only lit the ground just ahead of the car.
- `vehicle_lights.py build` encodes the mask directly: BC7 sRGB through `etcpak`, all ten mips, written in the stock projectors' Xbox One tiling (2D macro tiles with an XOR pipe/bank swizzle for mips 0-1, 1D 8x8 micro tiles for the rest) with the stock header and GUIDs. The tiling was derived from the stock files and matches them block for block.
- The renderer still samples the mask on actual geometry. Stock range, vehicle-specific color and activation are retained for the headlights; attenuation uses native profile 5. Road materials, depth, camera, tone mapping and exposure remain the game's responsibility. This mod does not add custom retroreflective materials.
- FH2 can render a separate shadow map per spot, but free roam normally skips the spotlight shadow pass and car presets don't request one. The optional DLL enables the native setup and draw gates and, at runtime, sets shadow type 2 (`preset+0x70`) on any active spot whose projected texture (`preset+0x78`, a `std::string`) contains `headlight`. Every car with a headlight projector therefore casts headlight shadows without editing its `LightPresets.bin`. It adds no maps beyond FH2's four nearest slots and leaves the native 1,024-pixel resolution alone.
- Each of the four shadow slots has caster bytes that become a draw mask (`game+0x11325A0`). The stock slot builds only the car bit, so only cars reached the map. With **Headlight world occlusion** on, the DLL also sets the world bit (`slot+0xC8`, mask bit 2). That bit makes the slot draw `TrackPresentation11` (`[[scene+8]+0x38]` vtable `+0x318`, `game+0x13A6A40`), which covers road surface, terrain, buildings, trees, walls and barriers. The engine's cull job already registers every queued slot as its own view (pass `13 + slot`, `game+0x135BF30`) and frustum-culls track objects into per-pass lists sized for 22 passes. So the world is drawn culled into the same depth map as the cars, not brute-forced. The bit is written just before the spot loop each frame while the feature is on, and cleared back to the stock mask when it's switched off.
- The world bit alone wasn't enough in game: cars blocked the beams but pillars and buildings didn't. The cull filter (`game+0x13541B0`) drops objects flagged bit 8 at `obj+0xB8` from every view except passes 6..12, the sun-shadow cascades. Bit 8 appears to mark the world's cascade-only shadow proxies, so world geometry never reached the spot passes. With world occlusion on, a byte patch widens that range to 6..16 so the headlight passes 13..16 take the same proxies as the sun. Switching the option off restores the original byte.
- Each such headlight gets its own map from its own position and orientation. The left and right lamps therefore occlude independently and their shadows overlap naturally. The maps follow body pitch, steering and suspension because they use the lamp's live transform. Traffic, parked and player cars are drawn every frame through the existing car bit, so moving cars update continuously.

### What is not verified or implemented

The mask shape, car data and DLL build have offline checks. The world-caster path was traced in the shipped executable, covering the flag bytes, mask bits, the draw dispatch and the per-pass cull registration. Car shadows and the beam shape have been confirmed in game. The world-proxy patch has not been observed in game yet. The texture's orientation, registration and appearance, the two headlight maps and moving traffic all still need gameplay validation.

Free-roam car paint does not sample spot shadow maps, so a car is shadowed on the road and world behind it but does not darken another car's body. Glass is drawn like the rest of the body, so windows block light. The penumbra comes from FH2's native map filtering, not from a lamp-size-dependent soft shadow. With more than four competing shadow-enabled lights, FH2 keeps the nearest four, so another car's lamps can take a slot. World occlusion draws extra geometry into up to four 1,024-pixel maps per frame; turn it off if frametime matters more.

## Build and install
1. With Python 3 and `pip install etcpak`, write the two projectors into a new directory:
   ```powershell
   python vehicle_lights.py build out\build
   ```
   Merge `out\build\mediaoverride` into the game's `Mount\mediaoverride`, backing up any existing files at the same two paths. To revert, delete those two files. `python vehicle_lights.py preview out\low-beam.png` writes the mask as a PNG for inspection.
2. For shadows, build the DLL with x64 LLVM-MinGW and the [FH2 Mod Platform headers](https://github.com/Trinculo54/FH2-Mod-Platform):
   ```powershell
   cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DFH2_PLATFORM_INCLUDE_DIR='<platform-include>'
   cmake --build build
   ```
   Install the DLL into Azimuth's `fh2-mods` directory. Under Mods, turn on **Headlight shadows** and optionally **Headlight world occlusion** (on by default once shadows are enabled). Values are saved in `FH2RealisticVehicleLights.ini` next to the DLL:
   ```ini
   [Shadows]
   Enabled=1
   WorldOcclusion=1
   ```
   If the supported game's instructions fail the byte check, the platform refuses either hook, or the shadow generator's vtable doesn't match, both features stay inactive. The log reports when the first headlight projector is switched to shadow maps.
## Compatibility and gameplay checks

BetterBlinkers adds projections for turn and reverse lamps; this mod doesn't change those controllers. Its beams are cloned from a headlamp preset and so inherit the headlight projector. Spots with a range under 5 m are therefore never given shadow maps, which leaves the four slots to the real headlamps. Because they use the same texture, their projected shape also follows the new mask; check that indicators still read clearly. PimpMyBulbs changes RGB and lens/glow parameters, which this mod leaves alone. The shadow DLL doesn't hook the color upload or indicator update sites. Compatibility was checked against their code, not in a combined gameplay session.

Before wider testing, aim both lamps at a wall about 25 m away and check that the step rises on the driver's right and the cutoff is above the hotspot. Compare dark road coverage, signs, lane markings and foreground exposure in the cockpit and chase cameras. Check a pop-up-lamp car, traffic moving across both beams, separate high beams, brakes, turn signals and a tinted car with both companion mods active. Test shadows and world occlusion on and off in the same scene and measure frametime. Check a traffic car crossing the beam, and a wall or tree line beside the road with nothing lit behind it. Also check which map slots are lost in dense traffic.

Run the offline checks with `python -m unittest discover -s tests -v`.

FH2 engine reference: Trinculo54's [Cars](https://fh2mods.com/developers/docs/guide/14-cars) and [Rendering, Lights and Post-processing](https://fh2mods.com/developers/docs/guide/17-rendering) chapters.
