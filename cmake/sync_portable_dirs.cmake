# Ensures portable <exeDir> runtime folders exist and copies any starter files
# from the source tree without failing on missing folders or overwriting existing user files.
if(NOT DEFINED SRC OR NOT DEFINED DST)
    message(FATAL_ERROR "SRC and DST must be defined")
endif()

foreach(_dir config exports instruments projects sounds models)
    file(MAKE_DIRECTORY "${DST}/${_dir}")
    if(IS_DIRECTORY "${SRC}/${_dir}")
        file(GLOB _items "${SRC}/${_dir}/*")
        foreach(_item ${_items})
            get_filename_component(_name "${_item}" NAME)
            if(NOT EXISTS "${DST}/${_dir}/${_name}")
                file(COPY "${_item}" DESTINATION "${DST}/${_dir}")
            endif()
        endforeach()
    endif()
endforeach()
