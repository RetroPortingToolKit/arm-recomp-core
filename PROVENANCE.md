# Provenance

Initial contents were extracted from `mstan/ndsrecomp`'s
`recompiler/armv4t` directory.

The implementation is project-authored clean-room code for ARM/Thumb decode,
IR, interpretation, and C code emission. Platform runtimes and generated game
code are intentionally outside this repository.

`profiles/armv8a_aarch64` comes from LASRecomp (MIT, (c) 2026 Peiikai, `LICENSE.LASRecomp` there), revision
`f637469b2d36ad392f7299983702b102fd54ba86`: `tools/lifter.py`, `tools/simd_c.py`, `runtime/cpu.h`,
`runtime/simd.h`, `runtime/simd_fp.h`.
