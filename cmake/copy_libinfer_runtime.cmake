# Copies prebuilt libinfer runtime libraries and backend subdirectories (cuda/, vulkan/, etc.)
# next to the target executable on Windows, Linux, and macOS.
if(NOT DEFINED SRC OR NOT DEFINED DST)
    message(FATAL_ERROR "SRC and DST must be defined")
endif()

file(MAKE_DIRECTORY "${DST}")

if(WIN32)
    file(GLOB _libs "${SRC}/*.dll" "${SRC}/infer_cli.exe")
elseif(APPLE)
    file(GLOB _libs "${SRC}/*.dylib" "${SRC}/*.so" "${SRC}/infer_cli")
else()
    file(GLOB _libs "${SRC}/*.so" "${SRC}/*.so.*" "${SRC}/infer_cli")
endif()

if(_libs)
    file(COPY ${_libs} DESTINATION "${DST}")
endif()

foreach(_subdir cuda vulkan opencl metal)
    if(IS_DIRECTORY "${SRC}/${_subdir}")
        file(COPY "${SRC}/${_subdir}" DESTINATION "${DST}")
    endif()
endforeach()
