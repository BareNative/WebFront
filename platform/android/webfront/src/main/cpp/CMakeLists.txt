# The AAR holds headers only (ADR-033): the Android Gradle Plugin wants a native build behind a Prefab package, so this one has a single
# interface target and compiles nothing.
cmake_minimum_required(VERSION 3.22)
project(webfront_headers LANGUAGES CXX)
add_library(webfront_headers INTERFACE)
