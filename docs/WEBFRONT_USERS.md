# Projects and products using WebFront

State on 2026-12-29, from public sources only. A project is listed when its build takes WebFront; one that only mentions
it is not. Being listed says nothing about the maturity of the project, nor that WebFront's maintainers support it.

## Projects

| Project | What it is | WebFront it takes |
| --- | --- | --- |
| [BeamFormers](https://github.com/james-smith-not-an-ia/BeamFormers) | Ultrasound beamforming explorer in 2D, 3D and 3D over time | [`src/CMakeLists.txt`](https://github.com/james-smith-not-an-ia/BeamFormers/blob/HEAD/src/CMakeLists.txt): 1.7.0 |
| [BeamFormers](https://github.com/Elodie-SALZEMANN/BeamFormers) (another project of the same name) | Simulator of ultrasound beamforming and of its artefacts, in French | [`cmake/Dependencies.cmake`](https://github.com/Elodie-SALZEMANN/BeamFormers/blob/HEAD/cmake/Dependencies.cmake): 0.8.0 |
| [FractalExplorer](https://github.com/james-smith-not-an-ia/fractal-explorer) | 2D and 3D fractals computed with Vulkan | [`src/CMakeLists.txt`](https://github.com/james-smith-not-an-ia/fractal-explorer/blob/HEAD/src/CMakeLists.txt): revision `5417b64b` (156 commits after 1.6.0) |
| [Halo](https://github.com/UnusMundusWave/Halo) | Inference engine in C++23 and Vulkan that shows the latent space of a language model, live | [`CMakeLists.txt`](https://github.com/UnusMundusWave/Halo/blob/HEAD/CMakeLists.txt): revision `7b68a126` (67 commits after 1.6.0) |
| [ImpactSim](https://github.com/camille-martin-paris/ImpactSim) | Vehicle crash simulator in C++23 | [`cmake/WebFront.cmake`](https://github.com/camille-martin-paris/ImpactSim/blob/HEAD/cmake/WebFront.cmake): revision `08f80270` (147 commits after 1.6.0) |
| [LocalMind](https://github.com/BareNative/LocalMind) | Local LLM inference engine, with a window or a headless interface in a browser | [`cmake/Dependencies.cmake`](https://github.com/BareNative/LocalMind/blob/HEAD/cmake/Dependencies.cmake): the `develop` branch |
| [Partition](https://github.com/ambroise-leclerc/Partition) | Piano practice with a score that follows the player, over USB MIDI | [`cmake/Dependencies.cmake`](https://github.com/ambroise-leclerc/Partition/blob/HEAD/cmake/Dependencies.cmake): revision `daf4ce5e` (184 commits after 1.6.0) |
| [ScanForge](https://github.com/ambroise-leclerc/ScanForge) | Point cloud viewer, converter and C++23 library | [`viewer/CMakeLists.txt`](https://github.com/ambroise-leclerc/ScanForge/blob/HEAD/viewer/CMakeLists.txt): 1.6.0 |
| [SiliconForge](https://github.com/ambroise-leclerc/SiliconForge) | Microcontroller emulator for firmware iteration | [`CMakeLists.txt`](https://github.com/ambroise-leclerc/SiliconForge/blob/HEAD/CMakeLists.txt): 1.7.0 |
| [VoxelKit](https://github.com/ambroise-leclerc/VoxelKit) | 4D medical and scientific image viewer | [`viewer/CMakeLists.txt`](https://github.com/ambroise-leclerc/VoxelKit/blob/HEAD/viewer/CMakeLists.txt): 1.7.0 |
| [WorldBolt](https://github.com/ambroise-leclerc/WorldBolt) | Research workshop for world models, starting with medical imaging | [`app/CMakeLists.txt`](https://github.com/ambroise-leclerc/WorldBolt/blob/HEAD/app/CMakeLists.txt): 1.7.0 |

Five of them are published from accounts other than the maintainer's and the BareNative organization. The search found
no released commercial product.

## Looked at and not listed

- **Mentions without a build dependency:** [MduX](https://github.com/Compliatory/MduX) (conventions taken from WebFront),
  [mddlog](https://github.com/Compliatory/mddlog) (a library WebFront can use, not the reverse),
  [cppmcache](https://github.com/ambroise-leclerc/cppmcache) (a compiler cache that builds WebFront to measure itself),
  [kagami](https://github.com/carrotciallo/kagami) (a design document cites a WebFront pull request), and indexes such as
  [llmref](https://github.com/reclear-io/llmref) (a copy of the documentation for coding tools).
- **Namesakes:** classes or projects called `WebFront` that have nothing to do with this library, for example in
  [function-battle](https://github.com/yunsmall/function-battle),
  [browser-terminal](https://github.com/tovy539/browser-terminal) and
  [IoTSwitch](https://github.com/passionbull/IoTSwitch).
- **Forks:** of the 13 public forks, 11 have no commit of their own, and the two others only carry commits titled as
  pull requests of this repository.
- **Package registries:** neither vcpkg nor Conan Center has a `webfront` package. The port and the recipe of this
  repository ([DISTRIBUTION](DISTRIBUTION.md)) are not published there.

## Method and limits

To repeat the search:

- GitHub code search, every page of results, for `BareNative/WebFront`, `ambroise-leclerc/WebFront`, `WebFront::WebFront`,
  `webfront/WebFront.hpp`, `webfront_use_native_window`, `webfront_embed_project`, `find_package(WebFront` and
  `webFront.cppFunction`, `webfront/Bridge.hpp`, `WEBFRONT_EMBED_WEBVIEW2` and `WEBFRONT_EMBED_WEBKITGTK`;
- GitHub search of repositories (`webfront in:name,description,readme`, restricted to C++, C and CMake so that every
  result can be read: GitHub returns at most 1,000), of commits, issues and pull requests, the list of forks, and a web search;
- then the build files of each candidate, to tell a dependency from a mention or a namesake.

What it cannot see: private repositories and closed source applications, other hosts than GitHub, and what GitHub's code
search does not index (it found nothing for LocalMind and Halo, which were reached through issues and the repository
search). This list is a lower bound.

To add a project, open an issue or a pull request with a link to the build file that takes WebFront.
