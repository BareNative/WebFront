# The pinned revisions of the C++ dependencies of WebFront: the build, the installed package (WebFrontInstall.cmake) and the
# vcpkg port and Conan recipe use these (the PackagePins CTest case checks the latter two). stdexec is the revision that this
# stdnet fetches by default (its STDNET_STDEXEC_TAG); change them together.
include_guard(GLOBAL)
set(WEBFRONT_STDNET_REVISION 8005774eabcba7e73188c02d2eeca2ff43c4ee3a)
set(WEBFRONT_STDEXEC_REVISION 7df6de8eeec667c8adce66fa5a3e17cfd6849e48)
