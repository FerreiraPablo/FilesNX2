# S2 CMake toolchain entry point (libounce platform toolchain).
set(_s2_roots "/opt/devkitpro")
if(DEFINED ENV{DEVKITPRO})
    list(PREPEND _s2_roots "$ENV{DEVKITPRO}")
endif()

set(_s2_toolchain "")
foreach(_s2_root IN LISTS _s2_roots)
    # libounce ships its platform toolchain file in this directory.
    file(GLOB _s2_candidates LIST_DIRECTORIES false "${_s2_root}/libounce/cmake/*.cmake")
    if(_s2_candidates)
        list(GET _s2_candidates 0 _s2_toolchain)
        break()
    endif()
endforeach()

if(NOT _s2_toolchain)
    message(FATAL_ERROR "libounce CMake toolchain not found under: ${_s2_roots}")
endif()

include("${_s2_toolchain}")
