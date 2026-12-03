# Third-party notices

Project Blacklist 360 is licensed under GPL-3.0 (see `LICENSE`). It builds on or adapts:

| Project | License | Use | URL |
|-|-|-|-|
| XenonRecomp / XenonAnalyse / XenonUtils | MIT | PPC recompiler, XEX loader (patched: `tools/patches/xenonrecomp_bl.patch`) | https://github.com/hedge-dev/XenonRecomp |
| XenosRecomp | MIT | Shader microcode translator, forked into `runtime/src/gpu/xenos/` (modified) | https://github.com/hedge-dev/XenosRecomp |
| UnleashedRecomp | GPL-3.0 | Reference runtime; kernel/XAM HLE patterns adapted | https://github.com/hedge-dev/UnleashedRecomp |
| Xenia | BSD-3-Clause | XEX patching code inside XenonUtils (`xex_patcher`); format reference (memory export stream layout, XMA, MM statistics) | https://github.com/xenia-project/xenia |
| simde | MIT | SIMD intrinsics used by recompiled code | https://github.com/simd-everywhere/simde |
| libmspack | LGPL-2.1 | LZX decompression inside XenonUtils | https://www.cabextract.org.uk/libmspack/ |
| tiny-AES-c | Unlicense | XEX decryption inside XenonUtils | https://github.com/kokke/tiny-AES-c |
| fmt | MIT | Formatting in XenonRecomp | https://github.com/fmtlib/fmt |
| toml++ | MIT | Config parsing in XenonRecomp | https://github.com/marzer/tomlplusplus |
| FFmpeg (n7.1) | LGPL-2.1+ | XMA audio decoding: libavutil + WMA Pro/XMA2 decoder subset, built unmodified from `external/ffmpeg` (`tools/ffmpeg/`, `runtime/ffmpeg_xma.cmake`) | https://ffmpeg.org |
| Dear ImGui (v1.91.9) | MIT | Settings overlay, vendored unmodified in `runtime/thirdparty/imgui/` | https://github.com/ocornut/imgui |
| AMD FidelityFX CAS | MIT | Sharpening filter math, reimplemented in `kPostPs` (`runtime/src/gpu/d3d11_renderer.cpp`) | https://github.com/GPUOpen-Effects/FidelityFX-CAS |
| SMAA (Jimenez, Echevarria, Masia, Navarro, Gutierrez) | MIT-style (`runtime/src/gpu/smaa/LICENSE.txt`) | `SMAA.hlsl`, `AreaTex.h`, `SearchTex.h` vendored unmodified in `runtime/src/gpu/smaa/` (commit 71c806a); anti-aliasing option | https://github.com/iryoku/smaa |
| NVIDIA Image Scaling SDK 1.0.3 (NVIDIA) | MIT (`runtime/src/gpu/nis/LICENSE.txt`) | `NIS_Config.h`, `NIS_Scaler.h` vendored unmodified in `runtime/src/gpu/nis/` (commit 35e13ba; `nis_hlsl.inc` = NIS_Scaler.h as a raw string); Upscaler=NIS option | https://github.com/NVIDIAGameWorks/NVIDIAImageScaling |
| Tracy (v0.11.1) | BSD-3-Clause | Optional profiler client (`-DBL_TRACY=ON`), from `external/tracy` | https://github.com/wolfpld/tracy |

The runtime started as a copy of 8gram Labs's Splinter Cell: Conviction recomp (TCSCC Recomp, GPL-3.0), and
later renderer fixes (GPU visibility via memory export, Hi-Z depth resolves, exposure) were ported from it.

Tom Clancy's Splinter Cell: Blacklist is the property of Ubisoft. This project contains no game data.
