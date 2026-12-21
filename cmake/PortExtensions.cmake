# Build extensions.
#
# PORT_EXTENSIONS lists .cmake files to include once a game executable target
# exists, with PORT_TARGET naming it. An extension may add sources, definitions,
# include directories and libraries to that target, and register runtime
# callbacks through port_extension.h. Empty by default.
set(PORT_EXTENSIONS "" CACHE STRING
    "Build extension .cmake files included after each game target is defined")

function(port_apply_extensions target)
    set(PORT_TARGET "${target}")
    foreach(extension IN LISTS PORT_EXTENSIONS)
        if(NOT EXISTS "${extension}")
            message(FATAL_ERROR "PORT_EXTENSIONS entry not found: ${extension}")
        endif()
        message(STATUS "Build extension (${target}): ${extension}")
        include("${extension}")
    endforeach()
endfunction()
