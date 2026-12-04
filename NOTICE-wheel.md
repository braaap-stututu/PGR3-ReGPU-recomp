# Notice: racing wheel support

The racing wheel code (`src/input/wheel.cpp`, `wheel.h`, `wheel_devices.h`, `wheel_effects.h`) came to this port from our
Project Gotham Racing 4 ReGPU port's racing wheel work (github.com/braaap-stututu/PGR4-ReGPU, upstream
github.com/zer0ducksgiven/PGR4-ReGPU, MIT), which takes its SDL wheel driver from Forza Motorsport 2 ReGPU
(https://github.com/zer0ducksgiven/Forza-Motorsport-2-ReGPU, MIT). Two parts of it come from the racing wheel driver of
**Forza Horizon 1: ReImagined** (https://github.com/FH1-ReImagined/ForzaHorizon1-ReImagined) and carry the BSD
3-Clause License, reproduced below:

- the device tables in `src/input/wheel_devices.h` (which axis and button of a known Logitech or Thrustmaster wheel,
  pedal set, shifter or handbrake is which), through Forza Motorsport 3 ReGPU's `src/input/wheel/wheel_logic.h`. Their
  own sources: JacKeTUs/simracing-hwdb, Project Motor Racing's device maps (Apkallu-Industries/Pitwall),
  gotzl/hid-fanatecff, mherbold/SimagicHPR, and Logitech's and PCGamingWiki's button tables;
- the Xbox 360 wheel's force feedback as the game drives it (`src/input/wheel_effects.h`, `src/kernel/imports_ff.cpp`):
  its ReXGlue SDK patches `0101`, `0129` and `0131`.

The force feedback from the handling (`src/physics/`), the driving inputs and steering hooks (`src/hooks/driver_inputs.cpp`,
`steering_linear.cpp`, `steering_anim.cpp`) are this port's and the PGR4 port's own work (MIT).

```text
BSD 3-Clause License

Copyright (c) 2026, Forza Horizon 1: ReImagined contributors

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

3. Neither the name of the copyright holder nor the names of its
   contributors may be used to endorse or promote products derived from
   this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```
