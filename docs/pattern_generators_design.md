# Generative & Modular Pattern Fill Suite

The pattern Fill popup has 11 deterministic generators (modes 7..17): Grids
Ch1-3, Bernoulli, Turing, Shift Register, Bounce, Fibonacci, Prime, Automata,
and Clock Divider. Generator parameter metadata is shared by the pattern
operations and UI through the `FillGenDesc` registry.

## Grids node data

The 25 Grids nodes are stored as 2,400 bytes at
`/System/grids_nodes.bin` on the SD card: 25 consecutive nodes, each with
three 32-byte channels. The Grids fill reads only the selected 96-byte node.
If the file is absent, too short, cannot be sought, or cannot be read fully,
the fill uses the built-in first node so the operation remains usable.

Generate simulator and SD-card asset copies with:

```sh
python3 tools/gen_grids_bin.py
```

The script writes `build/sim-sd/System/grids_nodes.bin` and
`build/sd-assets/System/grids_nodes.bin`. Copy the latter to the SD card's
`System/grids_nodes.bin` to enable all 25 nodes on hardware.

The host tests cover descriptor bounds, deterministic generator behavior,
UI routing and undo, and missing/corrupt/unreadable Grids data fallback.
