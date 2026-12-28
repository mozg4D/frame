# Moving nanotube clamp and diamond impact

Open [the scene](../../scenes/atomic-tube-impact.hash) to reproduce the [rendered result](atomic-tube-impact.mp4).

- Orange: bottom nanotube rings held by a Fixed selection. Their native Position track moves +1 angstrom along X at frame 120, then returns at frame 240.
- Green: free tip with continuous Force X = 0.025 eV/angstrom and a 0.02 angstrom/fs speed cap.
- Gold: 64-atom diamond crystal launched with Velocity X = -0.045 angstrom/fs.
- Blue: mobile carbon nanotube atoms.

All 640 atoms share one Atomic world. Use the common timeline Play. For reproducible physical timing, export the 0–240 range with the stored Viewport camera: 960x720, 60 fps, Time scale 120 fs/s (2 fs between frames, 480 fs total; frame zero is the initial state). Temperature is absolute zero and damping is 0.01. Time scale is 120 fs/s.

Run `node tests/scenes/generate-atomic-impact.mjs` to rebuild the scene, validate physical response and render H.264. Set FRAME_ATOMIC_OUTPUT to choose an output directory. The generator checks moving-clamp displacement, mobile-tube response, projectile deceleration, finite state, output physical time and WebGPU errors. It records final atom-position differences between the manual run and export; equality after the nonlinear collision is not asserted. The exported trajectory is checked independently against the expected physical outcomes.

Store/Restore concerns positions and resets the physical clock/velocities; the named Velocity selection initializes the projectile again on the next physical advance. Keep every interacting structure within this one Atomic owner; separate owners do not interact.
