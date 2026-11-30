from conan import ConanFile
from conan.tools.files import copy
import os


class HekateConan(ConanFile):
    name = "hekate"
    version = "0.1.0"
    license = "MIT"
    author = "Fred Mitchell fred.mitchell@gmx.de"
    url = "https://github.com/flajann2/hekate.git"
    description = "Hekate: powerful command-line parser for C++23"
    topics = ("command line", "parser", "dsl", "header-only")
    package_type = "header-library"
    exports_sources = "include/*"
    no_copy_source = True

    def package(self):
        # headers include the extensionless umbrella "hekate"
        copy(self, "*", src=os.path.join(self.source_folder, "include"),
             dst=os.path.join(self.package_folder, "include"))

    def package_info(self):
        self.cpp_info.bindirs = []
        self.cpp_info.libdirs = []

    def package_id(self):
        self.info.clear()
