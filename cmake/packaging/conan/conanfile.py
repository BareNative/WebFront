# Recipe of the WebFront checkout it sits in (docs/DISTRIBUTION.md):
#   conan create <checkout>/cmake/packaging/conan
# stdnet and stdexec are the revisions of cmake/WebFrontDependencies.cmake, verified by their archive digests.
import os

from conan import ConanFile
from conan.tools.cmake import CMake, CMakeToolchain, cmake_layout
from conan.tools.files import copy, get


class WebFrontConan(ConanFile):
    name = "webfront"
    version = "1.7.1"
    description = "C++23 header-only library serving a browser UI from a C++ application"
    homepage = "https://github.com/BareNative/WebFront"
    license = "Apache-2.0 OR CECILL-B"
    # The content depends on whether the compiler's standard library has std::execution: the settings stay in the package id.
    settings = "os", "arch", "compiler", "build_type"
    package_type = "header-library"

    def export_sources(self):
        root = os.path.join(self.recipe_folder, "..", "..", "..")
        for pattern in ("CMakeLists.txt", "LICENSE", "include/*", "cmake/*", "js/core/*", "js/mcp/*",
                        "js/regions/*", "js/services/*", "js/store/*", "test/driver/*", "test/unit/TemporaryDirectory.hpp",
                        "js/developer/starters/agent-guide.md"):
            copy(self, pattern, root, self.export_sources_folder, excludes="cmake/packaging/*")

    def layout(self):
        cmake_layout(self)

    def source(self):
        get(self, "https://github.com/ambroise-leclerc/stdnet/archive/8005774eabcba7e73188c02d2eeca2ff43c4ee3a.tar.gz",
            sha256="4be3a2b4ca8710c7e4db36ba7cf6ec91fd5d6136beaca347df71b9b0c084b434", destination="stdnet-source", strip_root=True)
        get(self, "https://github.com/NVIDIA/stdexec/archive/7df6de8eeec667c8adce66fa5a3e17cfd6849e48.tar.gz",
            sha256="5e31381f9f5fb3fdb4401ac5aab8d93848c2b82932ce45807eab8217d951fd99", destination="stdexec-source", strip_root=True)

    def generate(self):
        toolchain = CMakeToolchain(self)
        variables = toolchain.cache_variables
        variables["WEBFRONT_STDNET_SOURCE_DIR"] = os.path.join(self.source_folder, "stdnet-source").replace("\\", "/")
        variables["WEBFRONT_STDEXEC_SOURCE_DIR"] = os.path.join(self.source_folder, "stdexec-source").replace("\\", "/")
        variables["WEBFRONT_SBOM_STDNET_REVISION"] = "8005774eabcba7e73188c02d2eeca2ff43c4ee3a"
        variables["WEBFRONT_SBOM_STDEXEC_REVISION"] = "7df6de8eeec667c8adce66fa5a3e17cfd6849e48"
        for option in ("WEBFRONT_AUTODETECT_NATIVE", "WEBFRONT_BUILD_EXAMPLES", "WEBFRONT_ENABLE_TESTING", "ENABLE_CACHE",
                       "CMAKE_CXX_SCAN_FOR_MODULES"):
            variables[option] = False
        toolchain.generate()

    def build(self):
        CMake(self).configure()

    def package(self):
        CMake(self).install()

    def package_info(self):
        # The package brings its own CMake configuration files: CMakeDeps generates none.
        self.cpp_info.set_property("cmake_find_mode", "none")
        self.cpp_info.builddirs = ["share/cmake/WebFront", "lib/cmake/WebFrontBdd"]
        self.cpp_info.bindirs = []
        self.cpp_info.libdirs = []
