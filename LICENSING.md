# Licences

The port's own code and scripts are free for anyone to use, change and share. The author claims ownership of this work,
but does not attach a licence that restricts it. That only covers what the author wrote; the rest stays under its
owners' terms.

| Path or part | Is | Terms |
| --- | --- | --- |
| `ps5/`, `tools/`, `docker/`, `build.sh` | Code of this port, partly carried over from the other PS5 ports | Free to use |
| `patches/sims-ps5.patch` | Changes to [sims-legacy-macos](https://github.com/Joshspeakman/sims-legacy-macos) (fetched by the build) | MIT, as that project |
| `ps5/glue/perf_panel.h` | Performance panel from [outrun2-decomp](https://github.com/r4dius/outrun2-decomp) | MIT, notice in the file |
| `third_party/stb/stb_truetype.h` | Sean Barrett | Public domain / MIT |
| `third_party/fonts/` | Liberation fonts, shipped in the release in place of the Windows fonts | SIL OFL 1.1 |
| `art/` | Home-screen art with The Sims logo and characters | Electronic Arts' artwork and trademarks |
| RADV ([PS5_Mesa](https://github.com/mihawk-99/PS5_Mesa)), [PS5_Vulkan](https://github.com/mihawk-99/PS5_Vulkan), [PS5_PayloadSDK](https://github.com/mihawk-99/PS5_PayloadSDK) | Fetched by the toolchain step | MIT (Mesa); GPL-3.0 |

`LICENSE` is the GPL-3.0 text, which applies to a built title because it links the GPL-3.0 platform layer.

A built `eboot.bin` holds code recompiled from `Sims.exe`, and a packaged title holds your game files and fonts. Neither
belongs in the repository or in a public release.
