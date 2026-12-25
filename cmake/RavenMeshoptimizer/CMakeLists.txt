# meshoptimizer in a directory of its own, so cmake/RavenMeshoptimizer.cmake can give it optimized Debug flags.
# Only the files Raven calls are compiled.
set(sources "")
foreach(name allocator simplifier vcacheoptimizer)
    list(APPEND sources "${RAVEN_MESHOPTIMIZER_ROOT}/src/${name}.cpp")
endforeach()
add_library(RavenMeshoptimizer STATIC ${sources})
raven_third_party(RavenMeshoptimizer)
target_include_directories(RavenMeshoptimizer SYSTEM PUBLIC "${RAVEN_MESHOPTIMIZER_ROOT}/src")
