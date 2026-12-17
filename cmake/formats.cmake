# The editable model of a GEMS project and the DOS editor's file formats.
# docs/FORMATS.md describes the formats.

add_library(gemsformats STATIC core/gemsmodel.c core/gemsfile.c)
target_include_directories(gemsformats PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/core)
if(MSVC)
  target_compile_definitions(gemsformats PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(gemsformats PRIVATE -Wall -Wextra)
endif()

add_executable(gemsexport tools/gemsexport.c)
target_link_libraries(gemsexport PRIVATE gemsformats)

# Reads the kit given to it, like test_ship:  -DGEMS_KIT=<path>
add_executable(test_formats tests/test_formats.c)
target_link_libraries(test_formats PRIVATE gemsformats gemscore)
if(MSVC)
  target_compile_definitions(test_formats PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
if(GEMS_KIT)
  enable_testing()
  add_test(NAME formats COMMAND test_formats ${GEMS_KIT})
endif()
