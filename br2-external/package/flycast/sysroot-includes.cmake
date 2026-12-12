# Included by CMake right after Flycast's project() call (CMAKE_PROJECT_INCLUDE).
#
# Buildroot's SDL2 / curl / zlib CMake packages report the sysroot's usr/include
# as their include directory, and imported targets add it with -isystem. That
# puts it ahead of the C++ headers, and libstdc++'s "#include_next <stdlib.h>"
# then fails. The directory is the compiler's default anyway, so drop it from
# every imported target once the whole tree is configured.
function(bsplayer_strip_sysroot_includes_in dir)
    get_property(targets DIRECTORY "${dir}" PROPERTY IMPORTED_TARGETS)
    get_property(own DIRECTORY "${dir}" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(t IN LISTS targets own)
        foreach(prop INTERFACE_INCLUDE_DIRECTORIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES)
            get_target_property(dirs ${t} ${prop})
            if(dirs)
                set(kept "")
                foreach(d IN LISTS dirs)
                    if(d MATCHES "/usr/include/?$")
                        message(STATUS "flycast: dropping ${d} from ${t}")
                    else()
                        list(APPEND kept "${d}")
                    endif()
                endforeach()
                set_target_properties(${t} PROPERTIES ${prop} "${kept}")
            endif()
        endforeach()
    endforeach()
    get_property(subs DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
    foreach(s IN LISTS subs)
        bsplayer_strip_sysroot_includes_in("${s}")
    endforeach()
endfunction()

function(bsplayer_strip_sysroot_includes)
    bsplayer_strip_sysroot_includes_in("${CMAKE_SOURCE_DIR}")
endfunction()

if(CMAKE_CROSSCOMPILING)
    cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL bsplayer_strip_sysroot_includes)
endif()
