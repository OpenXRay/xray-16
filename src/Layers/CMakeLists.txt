add_subdirectory(xrAPI)

if (WIN32)
    add_subdirectory(xrRenderPC_R4)

    # It reads the textures for R5. The project of Visual Studio takes it from NuGet, here it has to be installed.
    find_package(directxtex CONFIG QUIET)
    if (directxtex_FOUND)
        add_subdirectory(xrRenderPC_R5)
    else()
        message(STATUS "The renderer R5 is left out: DirectXTex was not found, vcpkg has it as directxtex")
    endif()
endif()

add_subdirectory(xrRenderPC_GL)
