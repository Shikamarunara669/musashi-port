include(CheckIPOSupported)

option(PS2X_ENABLE_LTO "Link Release targets with interprocedural optimization" ON)

check_ipo_supported(RESULT IPO_SUPPORTED OUTPUT IPO_ERROR)

function(EnableFastReleaseMode TargetName)
    message("> Enabling optimization for: ${TargetName}")
    if(MSVC AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        # clang-cl. No fast math: the VU/FPU code depends on exact results, NaN tests and the rounding mode.
        target_compile_options(${TargetName} PRIVATE
            $<$<CONFIG:Release>:/O2>
            $<$<CONFIG:Release>:/Gy>
            $<$<CONFIG:Release>:/Gw>
            $<$<CONFIG:Release>:/GS->
            $<$<CONFIG:Release>:/fp:precise>
            $<$<CONFIG:Release>:/clang:-ffp-contract=off>
            $<$<CONFIG:Release>:/arch:AVX2>
        )
        get_target_property(_ps2x_type ${TargetName} TYPE)
        if(_ps2x_type STREQUAL "EXECUTABLE")
            target_link_options(${TargetName} PRIVATE $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)
        endif()
    elseif(MSVC)
        target_compile_options(${TargetName} PRIVATE
            $<$<CONFIG:Release>:
                /O2 # speed
                /Ob2 # inline aggressively
                /Oi # intrinsics
                /GL # whole program opt
                /Gy # function-level linking
                /Gw # global data in COMDAT
                /GF # string pooling
                /Zc:inline # remove unreferenced inline
                /fp:fast # fast math (graphics friendly)
                /DNDEBUG
                /arch:AVX2 # Advanced Vector Extensions 2
                /GS- # Disable Buffer Security Check (faster)
                /Qspectre- # Disable Spectre mitigations (faster)
            >
        )

        if(TARGET ${TargetName})
            target_link_options(${TargetName} PRIVATE
                $<$<CONFIG:Release>:
                    /LTCG # link-time code generation
                    /OPT:REF # remove unreferenced
                    /OPT:ICF # fold identical COMDATs
                >
            )
        endif()
    endif()

    # ThinLTO over thousands of generated functions needs many GB per link; iteration builds turn it off.
    if(NOT PS2X_ENABLE_LTO)
        return()
    endif()

    if(IPO_SUPPORTED)
        set_property(TARGET ${TargetName} PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
        # ThinLTO cache: a link after a small change reuses the optimized objects of every unchanged module
        # (minutes -> seconds for the big recompiled runner).
        get_target_property(_ps2x_type ${TargetName} TYPE)
        if(_ps2x_type STREQUAL "EXECUTABLE" OR _ps2x_type STREQUAL "SHARED_LIBRARY")
            if(APPLE)
                target_link_options(${TargetName} PRIVATE $<$<CONFIG:Release>:-Wl,-cache_path_lto,${CMAKE_BINARY_DIR}/lto-cache>)
            elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
                target_link_options(${TargetName} PRIVATE $<$<CONFIG:Release>:-Wl,--thinlto-cache-dir=${CMAKE_BINARY_DIR}/lto-cache>)
            endif()
        endif()
    else()
        message(WARNING "Interprocedural optimization not supported: ${ipo_error}")
    endif()
endfunction()