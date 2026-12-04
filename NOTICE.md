# Third-party code in this repository and in its releases

This project's own code is under the MIT licence ([LICENSE](LICENSE)). The third-party code below keeps its own
licence. No game data is included or licensed: Project Gotham Racing 3 belongs to its owners.

## FM4 ReGPU port (Aiden-Piercee) and FM2 ReGPU port (zer0ducksgiven), MIT

Most of `src/` (runtime: loader, memory, kernel/XAM imports, threads, audio/XMA, zip overlay, crash/hang diagnostics,
settings, log, user folder, static shader list) came to this port through our Forza Motorsport 3 ReGPU recomp
(github.com/braaap-stututu/FM3-ReGPU), which started it as a copy of
[Fuzzy-Rittersport-4-ReGPU](https://github.com/Aiden-Piercee/Fuzzy-Rittersport-4-ReGPU) commit
`69bdae44d22a9e0f52733ff55b9f1d0dd5e55b2b` (`src/`), itself built on
[Forza-Motorsport-2-ReGPU](https://github.com/zer0ducksgiven/Forza-Motorsport-2-ReGPU). It was adapted for PGR3: PGR3
guest addresses (`src/hooks/addresses.h`), `PGR3_*` switches, FM-only parts removed. The launcher in
`launcher/PGR3Launcher` is adapted from the FM3 launcher, itself from that project's `launcher/FM4Launcher`. Their
licence is the one FM2 ships:

```
MIT License

Copyright (c) 2026 zer0ducksgiven

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

The XMA trims in `src/audio/xma.cpp` are adapted from PGR4-ReGPU's `xma_trims.h`
(github.com/zer0ducksgiven/PGR4-ReGPU, MIT, same author and licence as above). The racing wheel code has its own
notice: [NOTICE-wheel.md](NOTICE-wheel.md).

## Submodules and local dependencies

Each one's licence file ships in a release's `licenses/` folder (`tools/package.ps1`).

- `thirdparty/ReXenon` (the recompiler, not in a release's binaries except its runtime headers): MIT, hedge-dev and
  contributors; with fmt, SIMDe, tiny-AES-c, toml++ and xxHash under their own licences.
- `thirdparty/ReGPU-vk` (the Vulkan ReGPU, linked into `pgr3.exe`): MIT, Copyright (c) 2026 Scott; with Vulkan
  Memory Allocator (MIT), volk (MIT) and the Vulkan headers (Apache 2.0 / MIT).
- `thirdparty/ReGPU` (the Direct3D 12 ReGPU and our patch stack): MIT.
- `thirdparty/meshoptimizer` (submodule): Copyright (c) 2016-2026 Arseny Kapoulkine, MIT.
- `thirdparty/ffmpeg` (not in the repository): an FFmpeg 8.1 LGPL shared build (BtbN), linked dynamically; the DLLs
  ship unmodified beside `pgr3.exe` under the LGPL (`licenses/ffmpeg-LICENSE.txt`). Source: https://ffmpeg.org and
  https://github.com/BtbN/FFmpeg-Builds.
- `thirdparty/fidelityfx` (not in the repository): AMD FidelityFX SDK, MIT; its upscaler and loader DLLs ship
  unmodified.
- `thirdparty/sdl3` (not in the repository): SDL 3 (racing wheels, gamepads, the launcher's Controls tab), Copyright (C)
  1997-2026 Sam Lantinga, zlib licence (`licenses/SDL3-LICENSE.txt`); `SDL3.dll` ships unmodified.
- `thirdparty/dxc` (not in the repository): Microsoft's DirectX Shader Compiler (`dxcompiler.dll`, `dxil.dll`),
  shipped unmodified under its licences (LLVM release licence, MIT, Microsoft's DXIL licence).
- `thirdparty/aa` (compiled into ReGPU's shaders; pinned commits in `thirdparty/aa/SOURCES.txt`): SMAA, Copyright (C)
  2013 Jorge Jimenez et al., MIT; CMAA 2, Copyright (c) Intel Corporation, Apache License 2.0; FXAA 3.11, Copyright
  (c) 2014 NVIDIA Corporation, BSD-style licence in its header.
- `thirdparty/openxr` (optional, not in the repository; VR): the OpenXR SDK headers and `openxr_loader.dll`, The
  Khronos Group Inc. and contributors, Apache License 2.0.
