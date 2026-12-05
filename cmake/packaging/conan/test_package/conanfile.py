# `conan create` builds the consumer project of test/cmake/package-consumer (Hello World) against the new package.
import os

from conan import ConanFile
from conan.tools.cmake import CMake


class WebFrontTestConan(ConanFile):
    settings = "os", "arch", "compiler", "build_type"
    generators = "CMakeDeps", "CMakeToolchain"

    def requirements(self):
        self.requires(self.tested_reference_str)

    def layout(self):
        self.folders.build = os.path.join("build", str(self.settings.build_type))
        self.folders.generators = os.path.join(self.folders.build, "generators")

    def build(self):
        root = os.path.abspath(os.path.join(self.source_folder, "..", "..", "..", ".."))
        cmake = CMake(self)
        cmake.configure(variables={"HELLO_WORLD_SOURCE": os.path.join(root, "examples", "hello-world", "HelloWorld.cpp").replace("\\", "/"),
                                   "CMAKE_CXX_SCAN_FOR_MODULES": "OFF"},
                        build_script_folder=os.path.join(root, "test", "cmake", "package-consumer"))
        cmake.build()

    def test(self):
        pass
